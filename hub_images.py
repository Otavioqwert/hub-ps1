"""Validação de imagens PS1 e decodificação ECM v1 sem dependências externas."""
import os
import re
import shutil
import stat
import tempfile
import wave
from pathlib import Path

FORMATS = {".cue", ".bin", ".img", ".iso", ".chd", ".pbp", ".ecm"}
SYNC = b"\x00" + b"\xff" * 10 + b"\x00"
MAX_IMAGE = 2 * 1024**3
RESERVE = 512 * 1024**2
FILE_RE = re.compile(r'^(\s*FILE\s+)(?:"([^"]+)"|(\S+))(\s+(\S+)\s*)$', re.I)
TRACK_RE = re.compile(r"^\s*TRACK\s+\d+\s+(\S+)\s*$", re.I)
INDEX_RE = re.compile(r"^\s*INDEX\s+01\s+(\d+):(\d+):(\d+)\s*$", re.I)


class ScanCancelled(RuntimeError):
    pass


def noop():
    pass


def linked(path):
    info = path.lstat()
    return stat.S_ISLNK(info.st_mode) or bool(
        getattr(info, "st_file_attributes", 0) & 0x400)


def safe_path(path, root=None, missing=False):
    path = Path(os.path.abspath(path))
    if root is not None:
        if not path.is_relative_to(root):
            raise ValueError("Arquivo fora da raiz selecionada.")
        current = path
        while current != root:
            try:
                if linked(current):
                    raise ValueError("Link ou ponto de reanálise ignorado.")
            except FileNotFoundError:
                if not missing:
                    raise
            current = current.parent
    return path.resolve(strict=not missing)


def read_exact(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("Imagem truncada.")
    return data


def _edc_table():
    table = []
    for byte in range(256):
        for _ in range(8):
            byte = (byte >> 1) ^ (0xD8018001 if byte & 1 else 0)
        table.append(byte)
    return table


EDC = _edc_table()
GF2 = [(n * 2) ^ (0x11D if n & 128 else 0) for n in range(256)]
GF3_INV = [0] * 256
for _n in range(256):
    GF3_INV[_n ^ GF2[_n]] = _n


def edc(data, seed=0):
    for byte in data:
        seed = (seed >> 8) ^ EDC[(seed ^ byte) & 255]
    return seed


def _interleave(rows, cols, stride, step):
    return [tuple(((row // 2) * stride + row % 2 + col * step)
                  % (rows * cols) for col in range(cols))
            for row in range(rows)]


P_ROWS = _interleave(86, 24, 2, 86)
Q_ROWS = _interleave(52, 43, 86, 88)


def parity(data, rows):
    left, right = bytearray(), bytearray()
    for positions in rows:
        a = b = 0
        for position in positions:
            value = data[position]
            a = GF2[a ^ value]
            b ^= value
        a = GF3_INV[GF2[a] ^ b]
        left.append(a)
        right.append(a ^ b)
    return left + right


def expand_sector(kind, payload):
    sector = bytearray(2352)
    sector[:12] = SYNC
    if kind == 1:
        sector[12:15] = payload[:3]
        sector[15] = 1
        sector[16:2064] = payload[3:]
        sector[2064:2068] = edc(sector[:2064]).to_bytes(4, "little")
    else:
        # XA records contain only the body; the original 16-byte header,
        # if present, is stored in a separate literal record.
        sector[16:20] = payload[:4]
        sector[20:20 + len(payload)] = payload
        end = 2072 if kind == 2 else 2348
        sector[end:end + 4] = edc(sector[16:end]).to_bytes(4, "little")
    if kind != 3:
        sector[2076:2248] = parity(sector[12:2076], P_ROWS)
        sector[2248:2352] = parity(sector[12:2248], Q_ROWS)
    return sector if kind == 1 else sector[16:]


def ecm_record(stream):
    first = read_exact(stream, 1)[0]
    kind, count = first & 3, (first >> 2) & 31
    more = first & 128
    shift = 5
    while more:
        byte = read_exact(stream, 1)[0]
        if shift > 26 or (shift == 26 and byte > 63):
            raise ValueError("Contagem ECM inválida.")
        count |= (byte & 127) << shift
        shift += 7
        more = byte & 128
    if kind == 0 and count == 0xffffffff:
        return None
    if count >= 0x7ffffffe:
        raise ValueError("Contagem ECM inválida.")
    return kind, count + 1


PACKED = (1, 2051, 2052, 2328)
EXPANDED = (1, 2352, 2336, 2336)


def ecm_size(stream, checkpoint=noop):
    if read_exact(stream, 4) != b"ECM\0":
        raise ValueError("Assinatura ECM inválida.")
    total = 0
    file_size = os.fstat(stream.fileno()).st_size
    while True:
        checkpoint()
        record = ecm_record(stream)
        if record is None:
            if stream.tell() + 4 != file_size or not total:
                raise ValueError("Final ECM inválido.")
            return total
        kind, count = record
        total += count * EXPANDED[kind]
        if total > MAX_IMAGE:
            raise ValueError("Imagem ECM excede o limite de 2 GiB.")
        skip = count * PACKED[kind]
        if stream.tell() + skip > file_size - 4:
            raise ValueError("ECM truncado.")
        stream.seek(skip, os.SEEK_CUR)


def decode_ecm(stream, output, expected, checkpoint=noop, progress=None):
    stream.seek(0)
    if read_exact(stream, 4) != b"ECM\0":
        raise ValueError("Assinatura ECM inválida.")
    checksum = total = 0
    last_check = last_progress = 0
    while True:
        checkpoint()
        record = ecm_record(stream)
        if record is None:
            break
        kind, count = record
        if total + count * EXPANDED[kind] > expected:
            raise ValueError("ECM alterado durante a conversão.")
        while count:
            if kind == 0:
                take = min(count, 256 * 1024)
                data = read_exact(stream, take)
            else:
                take = 1
                data = expand_sector(kind, read_exact(stream, PACKED[kind]))
            output.write(data)
            checksum = edc(data, checksum)
            total += len(data)
            count -= take
            if total - last_check >= 256 * 1024:
                checkpoint()
                last_check = total
            if progress and total - last_progress >= 8 * 1024**2:
                progress(total, expected)
                last_progress = total
    if total != expected or checksum != int.from_bytes(read_exact(stream, 4), "little") or stream.read(1):
        raise ValueError("Checksum EDC do ECM não confere.")


def publish(temporary, destination):
    # Nunca substitui arquivos existentes, inclusive em caso de corrida.
    if os.name == "nt":
        os.rename(temporary, destination)
    else:
        os.link(temporary, destination)
        temporary.unlink()


def convert_ecm(source, connection, checkpoint=noop, progress=None, root=None):
    source = safe_path(source, root)
    destination = source.with_suffix("")
    if destination.suffix.lower() not in {".bin", ".img", ".iso"}:
        destination = source.with_suffix(".bin")
    safe_path(destination, root, missing=True)
    source_stat = source.stat()
    connection.execute("""CREATE TABLE IF NOT EXISTS ecm_conversions (
        source TEXT PRIMARY KEY, source_size INTEGER, source_mtime INTEGER,
        destination TEXT, output_size INTEGER, output_mtime INTEGER)""")
    row = connection.execute("SELECT source_size, source_mtime, destination, output_size, output_mtime "
                             "FROM ecm_conversions WHERE source=?", (str(source),)).fetchone()
    if destination.exists():
        output_stat = destination.stat()
        if row == (source_stat.st_size, source_stat.st_mtime_ns, str(destination),
                   output_stat.st_size, output_stat.st_mtime_ns):
            return destination, False
        raise ValueError("Destino já existe; arquivo preservado, sem sobrescrever.")
    temporary = None
    try:
        with source.open("rb") as stream:
            expected = ecm_size(stream, checkpoint)
            if shutil.disk_usage(destination.parent).free < expected + RESERVE:
                raise ValueError("Espaço insuficiente (reserva de 512 MiB).")
            with tempfile.NamedTemporaryFile(dir=destination.parent, prefix=".hub-ecm-",
                                             suffix=".part", delete=False) as output:
                temporary = Path(output.name)
                def report(done, size):
                    if shutil.disk_usage(destination.parent).free < RESERVE:
                        raise ValueError("Reserva de espaço atingida.")
                    if progress:
                        progress(done, size)
                decode_ecm(stream, output, expected, checkpoint, report)
                output.flush()
                os.fsync(output.fileno())
        checkpoint()
        if (source.stat().st_size, source.stat().st_mtime_ns) != (
                source_stat.st_size, source_stat.st_mtime_ns):
            raise ValueError("ECM alterado durante a conversão.")
        publish(temporary, destination)
        temporary = None
        info = destination.stat()
        connection.execute("INSERT OR REPLACE INTO ecm_conversions VALUES (?,?,?,?,?,?)",
                           (str(source), source_stat.st_size, source_stat.st_mtime_ns,
                            str(destination), info.st_size, info.st_mtime_ns))
        return destination, True
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def _sector_reader(stream, stride, offset, start=0, mode=None):
    def read(lba):
        if lba < 0:
            raise ValueError("Setor inválido.")
        stream.seek((start + lba) * stride)
        if stride == 2352:
            header = read_exact(stream, 24)
            if header[:12] != SYNC or header[15] not in (1, 2):
                raise ValueError("Setor de CD inválido.")
            if mode is not None and header[15] != mode:
                raise ValueError("Modo da faixa não confere com o CUE.")
            data_offset = 16 if header[15] == 1 else 24
            if header[15] == 2 and (header[16:20] != header[20:24] or header[18] & 32):
                raise ValueError("Setor XA não contém dados Form 1.")
            stream.seek((start + lba) * stride + data_offset)
        else:
            stream.seek(offset, os.SEEK_CUR)
        return read_exact(stream, 2048)
    return read


def _extent(record):
    return (int.from_bytes(record[2:6], "little"),
            int.from_bytes(record[10:14], "little"))


def _read_extent(read, lba, size, maximum):
    if not 0 < size <= maximum:
        raise ValueError("Estrutura ISO9660 inválida ou grande demais.")
    return b"".join(read(lba + n) for n in range((size + 2047) // 2048))[:size]


def _directory(read, lba, size):
    data = _read_extent(read, lba, size, 1024**2)
    pos = 0
    entries = {}
    while pos < len(data):
        length = data[pos]
        if not length:
            pos = (pos // 2048 + 1) * 2048
            continue
        record = data[pos:pos + length]
        if length < 34 or len(record) != length or 33 + record[32] > length:
            raise ValueError("Diretório ISO9660 inválido.")
        name = record[33:33 + record[32]].decode("ascii", errors="replace")
        if name not in ("\0", "\1"):
            entries[name.split(";")[0].upper()] = (*_extent(record), bool(record[25] & 2))
        pos += length
    return entries


def _is_ps1(read):
    pvd = None
    for lba in range(16, 32):
        descriptor = read(lba)
        if descriptor[1:6] != b"CD001" or descriptor[6] != 1:
            break
        if descriptor[0] == 1:
            pvd = descriptor
            break
        if descriptor[0] == 255:
            break
    if pvd is None or pvd[156] < 34:
        raise ValueError("Imagem sem sistema de arquivos ISO9660.")
    root = _directory(read, *_extent(pvd[156:190]))
    if "SYSTEM.CNF" in root and not root["SYSTEM.CNF"][2]:
        lba, size, _ = root["SYSTEM.CNF"]
        config = _read_extent(read, lba, size, 65536).decode("ascii", errors="replace")
        match = re.search(r"(?im)^\s*BOOT\s*=\s*cdrom:\s*([^\r\n]+)", config)
        if not match:
            raise ValueError("SYSTEM.CNF sem BOOT de PS1 (BOOT2 não é PS1).")
        parts = [part.split(";")[0].upper() for part in
                 match[1].strip().strip('"').replace("\\", "/").split("/") if part]
    else:
        parts = ["PSX.EXE"]
    if not parts or len(parts) > 8:
        raise ValueError("Executável PS1 inválido.")
    directory = root
    for part in parts[:-1]:
        lba, size, is_dir = directory.get(part, (0, 0, False))
        if not is_dir:
            raise ValueError("Diretório do executável PS1 ausente.")
        directory = _directory(read, lba, size)
    lba, size, is_dir = directory.get(parts[-1], (0, 0, True))
    if is_dir or size < 2048 or read(lba)[:8] != b"PS-X EXE":
        raise ValueError("Executável PS-X EXE ausente ou inválido.")


def validate_disc(path, stride=None, start=0, mode=None):
    size = path.stat().st_size
    with path.open("rb") as stream:
        if stride is None:
            stride = 2352 if stream.read(12) == SYNC else 2048
        if size % stride or size < (start + 17) * stride:
            raise ValueError("Tamanho de imagem incompatível com setores de CD.")
        _is_ps1(_sector_reader(stream, stride, 8 if stride == 2336 else 0, start, mode))


def cue_text(path):
    if path.stat().st_size > 1024**2:
        raise ValueError("CUE excede 1 MiB.")
    data = path.read_bytes()
    try:
        return data.decode("utf-8-sig")
    except UnicodeDecodeError:
        return data.decode("cp1252")


def cue_track_path(cue, name, root=None, missing=False):
    relative = Path(name.replace("\\", "/"))
    if relative.is_absolute() or relative.drive or ":" in str(relative):
        raise ValueError("Referência absoluta no CUE.")
    path = safe_path(cue.parent / relative, root, missing)
    if not path.is_relative_to(cue.parent) or path == cue:
        raise ValueError("Faixa fora da pasta do CUE.")
    return path


def resolve_cue(cue, connection, checkpoint=noop, progress=None, root=None):
    changed = False
    converted = 0
    lines = []
    for line in cue_text(cue).splitlines(keepends=True):
        match = FILE_RE.match(line.rstrip("\r\n"))
        if match:
            track = cue_track_path(cue, match[2] or match[3], root, missing=True)
            if track.suffix.lower() == ".ecm":
                track, fresh = convert_ecm(track, connection, checkpoint, progress, root)
                converted += fresh
                ending = line[len(line.rstrip("\r\n")):]
                line = match[1] + '"' + track.relative_to(cue.parent).as_posix() + '"' + match[4] + ending
                changed = True
            elif not track.is_file():
                encoded = Path(str(track) + ".ecm")
                if encoded.is_file():
                    _, fresh = convert_ecm(encoded, connection, checkpoint, progress, root)
                    converted += fresh
        lines.append(line)
    if not changed:
        return cue, converted
    sidecar = cue.with_name(cue.stem + ".hub-decoded.cue")
    safe_path(sidecar, root, missing=True)
    data = "".join(lines).encode("utf-8")
    if sidecar.exists():
        if sidecar.stat().st_size != len(data) or sidecar.read_bytes() != data:
            raise ValueError("CUE convertido já existe com conteúdo diferente.")
        return sidecar, converted
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=cue.parent, prefix=".hub-cue-", suffix=".part",
                                         delete=False) as output:
            temporary = Path(output.name)
            output.write(data)
        checkpoint()
        publish(temporary, sidecar)
        temporary = None
        return sidecar, converted
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def inspect_cue(cue, root=None):
    tracks = {}
    current = None
    entry = None
    for line in cue_text(cue).splitlines():
        if re.match(r"^\s*FILE\b", line, re.I):
            match = FILE_RE.match(line)
            if not match:
                raise ValueError("Referência FILE inválida no CUE.")
            current = cue_track_path(cue, match[2] or match[3], root)
            file_type = match[5].upper()
            if file_type not in {"BINARY", "WAVE"} or not current.is_file():
                raise ValueError("Tipo de faixa não suportado ou arquivo ausente.")
            if current in tracks and tracks[current][0] != file_type:
                raise ValueError("Tipo de faixa inconsistente.")
            tracks.setdefault(current, (file_type, []))
            entry = None
        elif re.match(r"^\s*TRACK\b", line, re.I):
            match = TRACK_RE.match(line)
            if not match or current is None:
                raise ValueError("TRACK inválido no CUE.")
            entry = [match[1].upper(), None]
            tracks[current][1].append(entry)
        elif re.match(r"^\s*INDEX\s+01\b", line, re.I):
            match = INDEX_RE.match(line)
            if not match or entry is None or entry[1] is not None:
                raise ValueError("INDEX 01 inválido no CUE.")
            minute, second, frame = map(int, match.groups())
            if second >= 60 or frame >= 75:
                raise ValueError("Tempo de faixa inválido.")
            entry[1] = (minute * 60 + second) * 75 + frame
    data_found = False
    modes = {"AUDIO": (2352, None), "MODE1/2048": (2048, 1),
             "MODE1/2352": (2352, 1), "MODE2/2352": (2352, 2)}
    for track, (file_type, entries) in tracks.items():
        if not entries or any(mode not in modes or start is None for mode, start in entries):
            raise ValueError("Faixa sem TRACK/INDEX ou modo não suportado.")
        if file_type == "WAVE":
            if any(mode != "AUDIO" for mode, _ in entries):
                raise ValueError("WAVE deve ser faixa de áudio.")
            try:
                with wave.open(str(track), "rb") as audio:
                    if (audio.getnchannels(), audio.getsampwidth(), audio.getframerate()) != (2, 2, 44100):
                        raise ValueError("WAVE não é áudio de CD.")
                    if any(start * 588 >= audio.getnframes() for _, start in entries):
                        raise ValueError("INDEX fora da faixa WAVE.")
            except wave.Error as error:
                raise ValueError("WAVE inválido.") from error
            continue
        strides = {modes[mode][0] for mode, _ in entries}
        if len(strides) != 1:
            raise ValueError("Tamanhos de setor misturados no mesmo arquivo.")
        stride = strides.pop()
        size = track.stat().st_size
        starts = [start for _, start in entries]
        if size % stride or starts != sorted(set(starts)) or any(start * stride >= size for start in starts):
            raise ValueError("Faixa vazia, truncada ou INDEX fora do arquivo.")
        for mode, start in entries:
            if mode != "AUDIO" and not data_found:
                validate_disc(track, stride, start, modes[mode][1])
                data_found = True
    if not data_found:
        raise ValueError("CUE sem faixa de dados PS1 reconhecida.")
    return set(tracks)


def inspect_image(raw_path, root=None):
    path = safe_path(raw_path, root)
    suffix = path.suffix.lower()
    if suffix not in FORMATS - {".ecm"} or not path.is_file():
        raise ValueError("Formato de imagem não suportado.")
    size = path.stat().st_size
    if not size:
        raise ValueError("Arquivo vazio.")
    if suffix == ".cue":
        size += sum(track.stat().st_size for track in inspect_cue(path, root))
    elif suffix in {".bin", ".img", ".iso"}:
        validate_disc(path)
    elif suffix == ".chd":
        with path.open("rb") as stream:
            header = read_exact(stream, 16)
        length, version = int.from_bytes(header[8:12], "big"), int.from_bytes(header[12:16], "big")
        if header[:8] != b"MComprHD" or {3: 120, 4: 108, 5: 124}.get(version) != length or size <= length:
            raise ValueError("Cabeçalho CHD inválido.")
    elif suffix == ".pbp":
        with path.open("rb") as stream:
            header = read_exact(stream, 40)
            offsets = [int.from_bytes(header[n:n+4], "little") for n in range(8, 40, 4)]
            if header[:4] != b"\0PBP" or offsets != sorted(offsets) or offsets[0] < 40 or offsets[-1] >= size:
                raise ValueError("Cabeçalho PBP inválido.")
            stream.seek(offsets[-1])
            if not stream.read(16).startswith((b"PSISOIMG0000", b"PSTITLEIMG000000")):
                raise ValueError("PBP sem imagem PS1 reconhecida.")
    return path.stem.removesuffix(".hub-decoded"), suffix[1:].upper(), size, str(path)


def prepare_image(raw_path, connection, checkpoint=noop, progress=None, root=None):
    path = safe_path(raw_path, root)
    converted = 0
    if path.suffix.lower() == ".ecm":
        path, fresh = convert_ecm(path, connection, checkpoint, progress, root)
        converted += fresh
    if path.suffix.lower() == ".cue":
        path, count = resolve_cue(path, connection, checkpoint, progress, root)
        converted += count
    return inspect_image(path, root), converted
