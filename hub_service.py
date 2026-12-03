"""Worker local da biblioteca. Recebe JSON pela entrada padrão."""
import json
from pathlib import Path
import re
import sqlite3
import sys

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
    return {"games": games, "added": added, "errors": errors}


def main():
    try:
        if len(sys.argv) != 2:
            raise ValueError("Informe o caminho do banco da biblioteca.")
        request = json.load(sys.stdin.buffer)
        paths = request.get("paths") if isinstance(request, dict) else None
        if not isinstance(paths, list) or any(not isinstance(path, str) for path in paths):
            raise ValueError("O pedido deve conter uma lista de caminhos.")
        response = catalog(Path(sys.argv[1]), paths)
    except (OSError, ValueError, sqlite3.Error) as error:
        print(json.dumps({"error": str(error)}))
        return 1

    print(json.dumps(response))
    return 0


if __name__ == "__main__":
    sys.exit(main())
