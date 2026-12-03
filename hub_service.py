"""Worker local da biblioteca. Recebe JSON pela entrada padrão."""
import json
import hashlib
import os
import tempfile
from pathlib import Path
import re
import sqlite3
import sys
from urllib.parse import urlencode, quote
from urllib.request import Request, urlopen

FORMATS = {".cue", ".bin", ".iso", ".chd", ".pbp"}
CUE_FILE = re.compile(r'^\s*FILE\s+(?:"([^"]+)"|(\S+))\s+\S+', re.IGNORECASE)
COLUMNS = ("id", "title", "format", "bytes", "path")


def inspect_image(raw_path):
    path = Path(raw_path).resolve(strict=True)
    suffix = path.suffix.lower()
    if suffix not in FORMATS or not path.is_file():
        raise ValueError("Selecione uma imagem CUE, BIN, ISO, CHD ou PBP.")

    size = path.stat().st_size
    if not size:
        raise ValueError("O arquivo está vazio.")

    if suffix == ".cue":
        if size > 1024 * 1024:
            raise ValueError("O arquivo CUE excede 1 MiB.")
        tracks = set()
        for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
            if not re.match(r"^\s*FILE\b", line, re.IGNORECASE):
                continue
            match = CUE_FILE.match(line)
            if not match:
                raise ValueError("Referência FILE inválida no CUE.")
            relative = Path((match[1] or match[2]).replace("\\", "/"))
            if relative.is_absolute() or relative.drive or ":" in str(relative):
                raise ValueError("O CUE precisa referenciar faixas na sua própria pasta.")
            track = (path.parent / relative).resolve()
            if not track.is_relative_to(path.parent) or not track.is_file() or track == path:
                raise ValueError(f"Faixa ausente ou fora da pasta do CUE — {relative}")
            tracks.add(track)
        if not tracks:
            raise ValueError("O CUE não referencia nenhuma faixa.")
        for track in tracks:
            track_size = track.stat().st_size
            if not track_size:
                raise ValueError(f"Faixa vazia — {track.name}")
            size += track_size

    return path.stem, suffix[1:].upper(), size, str(path)


def catalog(database, paths):
    database.parent.mkdir(parents=True, exist_ok=True)
    errors = []
    added = 0
    with sqlite3.connect(database) as connection:
        connection.execute("""
            CREATE TABLE IF NOT EXISTS games (
                id INTEGER PRIMARY KEY,
                title TEXT NOT NULL,
                format TEXT NOT NULL,
                bytes INTEGER NOT NULL,
                path TEXT NOT NULL UNIQUE
            )
        """)
        for path in paths:
            try:
                image = inspect_image(path)
            except (OSError, ValueError, RuntimeError) as error:
                errors.append({"file": Path(path).name, "message": str(error)})
                continue
            result = connection.execute(
                "INSERT OR IGNORE INTO games (title, format, bytes, path) VALUES (?, ?, ?, ?)",
                image,
            )
            if result.rowcount:
                added += 1
            else:
                connection.execute("UPDATE games SET bytes = ? WHERE path = ?", image[2:])

        games = [
            dict(zip(COLUMNS, row))
            for row in connection.execute(
                "SELECT id, title, format, bytes, path FROM games ORDER BY title COLLATE NOCASE, id"
            )
        ]
    for game in games:
        game["available"] = Path(game["path"]).is_file()
        game["extract_bytes"] = 0  # As imagens locais já estão prontas para abrir.
    return {"games": games, "added": added, "errors": errors}


def prepare(database, game_id):
    with sqlite3.connect(database) as connection:
        row = connection.execute("SELECT path FROM games WHERE id = ?", (game_id,)).fetchone()
    if row is None:
        raise ValueError("O jogo não está mais no catálogo.")

    _, _, _, path = inspect_image(row[0])
    return {"launch_path": path}


def search_archive(query):
    query = query.strip()
    if not query or len(query) > 150:
        raise ValueError("Informe um termo de busca de até 150 caracteres.")
    # Os termos são tratados como texto, sem permitir alterar a consulta Lucene.
    terms = re.findall(r"[\w]+", query, flags=re.UNICODE)
    if not terms:
        raise ValueError("Informe um termo de busca válido.")
    phrase = " AND ".join('"' + term + '"' for term in terms[:12])
    params = urlencode({
        "q": f"mediatype:software AND (playstation OR ps1 OR psx) AND ({phrase})",
        "fl[]": ["identifier", "title"],
        "rows": 40,
        "page": 1,
        "output": "json",
    }, doseq=True)
    request = Request(
        "https://archive.org/advancedsearch.php?" + params,
        headers={"User-Agent": "HubPS1/0.1 (local library)"},
    )
    with urlopen(request, timeout=20) as response:
        data = json.load(response)
    results = []
    for item in data.get("response", {}).get("docs", []):
        identifier = item.get("identifier")
        title = item.get("title")
        if isinstance(identifier, str) and isinstance(title, str):
            results.append({"identifier": identifier, "title": title})
    return {"archive_results": results}


def archive_files(identifier):
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,100}", identifier) or identifier in {".", ".."}:
        raise ValueError("Identificador do Internet Archive inválido.")
    request = Request("https://archive.org/metadata/" + quote(identifier, safe=""),
                      headers={"User-Agent": "HubPS1/0.1"})
    with urlopen(request, timeout=20) as response:
        data = json.load(response)
    if data.get("is_dark") or data.get("metadata", {}).get("access-restricted-item") == "true":
        raise ValueError("Este item tem acesso restrito no Internet Archive.")
    files = []
    for item in data.get("files", []):
        name = item.get("name", "")
        if (not isinstance(name, str) or Path(name).suffix.lower() not in {".chd", ".iso", ".pbp"}
                or item.get("private") in ("true", True)):
            continue
        try:
            size = int(item.get("size", 0))
        except (ValueError, TypeError):
            continue
        if size > 0:
            files.append({"name": name, "size": size, "sha1": item.get("sha1", "")})
    return {"archive_files": files, "identifier": identifier}


def install_archive(database, identifier, filename):
    metadata = archive_files(identifier)
    item = next((entry for entry in metadata["archive_files"] if entry["name"] == filename), None)
    if not item:
        raise ValueError("Arquivo indisponível para download.")
    directory = database.parent / "downloads" / identifier
    directory.mkdir(parents=True, exist_ok=True)
    safe_name = Path(filename.replace("\\", "/")).name
    if safe_name in ("", ".", "..") or ":" in safe_name:
        raise ValueError("Nome de arquivo inválido.")
    destination = directory / safe_name
    if destination.exists():
        raise ValueError("Já existe um arquivo com esse nome na pasta de downloads.")
    request = Request("https://archive.org/download/" + quote(identifier, safe="") + "/" +
                      quote(filename, safe="/"), headers={"User-Agent": "HubPS1/0.1"})
    temporary = None
    try:
        with urlopen(request, timeout=30) as response, tempfile.NamedTemporaryFile(
                dir=directory, prefix=".hub-", suffix=".part", delete=False) as output:
            temporary = Path(output.name)
            sha1 = hashlib.sha1()
            total = 0
            last_percent = -1
            while chunk := response.read(1024 * 256):
                total += len(chunk)
                if total > item["size"]:
                    raise ValueError("Download maior que o tamanho informado pelo Archive.")
                output.write(chunk)
                sha1.update(chunk)
                percent = total * 100 // item["size"]
                if percent != last_percent:
                    print(json.dumps({"progress": percent}), file=sys.stderr, flush=True)
                    last_percent = percent
        if total != item["size"]:
            raise ValueError("Download incompleto.")
        if item["sha1"] and sha1.hexdigest().lower() != item["sha1"].lower():
            raise ValueError("O SHA-1 do arquivo baixado não corresponde ao catálogo.")
        # Link é atômico e não sobrescreve um arquivo criado concorrentemente.
        os.link(temporary, destination)
        temporary.unlink()
        temporary = None
        result = catalog(database, [str(destination)])
        result["installed_path"] = str(destination)
        return result
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def main():
    try:
        if len(sys.argv) != 2:
            raise ValueError("Informe o caminho do banco da biblioteca.")
        request = json.load(sys.stdin.buffer)
        if not isinstance(request, dict):
            raise ValueError("Formato de pedido inválido.")
        database = Path(sys.argv[1])
        if "archive_files" in request:
            response = archive_files(request["archive_files"])
        elif "install_archive" in request:
            item = request["install_archive"]
            response = install_archive(database, item["identifier"], item["name"])
        elif "search_archive" in request:
            query = request["search_archive"]
            if not isinstance(query, str):
                raise ValueError("Termo de busca inválido.")
            response = search_archive(query)
        elif "prepare_id" in request:
            game_id = request["prepare_id"]
            if type(game_id) is not int or game_id <= 0:
                raise ValueError("ID de jogo inválido.")
            response = prepare(database, game_id)
        else:
            paths = request.get("paths")
            if not isinstance(paths, list) or any(not isinstance(path, str) for path in paths):
                raise ValueError("O pedido deve conter uma lista de caminhos.")
            response = catalog(database, paths)
    except (OSError, ValueError, RuntimeError, sqlite3.Error, TypeError, KeyError) as error:
        print(json.dumps({"error": str(error)}))
        return 1

    print(json.dumps(response))
    return 0


if __name__ == "__main__":
    sys.exit(main())
