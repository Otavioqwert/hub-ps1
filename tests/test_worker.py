import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


WORKER = Path(__file__).resolve().parents[1] / "hub_service.py"


class WorkerTest(unittest.TestCase):
    def setUp(self):
        storage = tempfile.TemporaryDirectory()
        self.addCleanup(storage.cleanup)
        self.root = Path(storage.name)
        self.database = self.root / "catalog.sqlite3"

    def call_worker(self, *images):
        run = subprocess.run(
            [sys.executable, str(WORKER), str(self.database)],
            input=json.dumps({"paths": [str(image) for image in images]}),
            text=True,
            capture_output=True,
            check=True,
        )
        return json.loads(run.stdout)

    def test_import_persists_and_deduplicates_by_path(self):
        image = self.root / "Trilha à noite.chd"
        image.write_bytes(b"CHD fixture")
        first = self.call_worker(image, image)
        self.assertEqual(first["added"], 1)
        self.assertFalse(first["errors"])
        self.assertEqual(first["games"][0]["title"], "Trilha à noite")
        self.assertEqual(self.call_worker()["games"], first["games"])
        self.assertEqual(image.read_bytes(), b"CHD fixture")

    def test_cue_keeps_tracks_together_and_reports_missing_files(self):
        track = self.root / "faixa 01.bin"
        track.write_bytes(b"tracks")
        cue = self.root / "Completo.cue"
        data = 'FILE "faixa 01.bin" BINARY\nFILE "faixa 01.bin" BINARY\n'
        cue.write_text(data, encoding="utf-8")
        broken = self.root / "Incompleto.cue"
        broken.write_text('FILE "ausente.bin" BINARY\n', encoding="utf-8")

        response = self.call_worker(cue, broken)
        self.assertEqual(response["added"], 1)
        self.assertEqual(response["games"][0]["bytes"], len(data.encode()) + 6)
        self.assertEqual(response["errors"][0]["file"], broken.name)


if __name__ == "__main__":
    unittest.main()
