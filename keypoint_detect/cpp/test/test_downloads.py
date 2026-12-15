import hashlib
import http.server
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import tempfile
import threading
import unittest


MODELS = Path(__file__).resolve().parents[2] / "models"


class DownloadTests(unittest.TestCase):
    def test_slim_finishes_other_models_and_recovers_on_rerun(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(MODELS, root / "models", ignore=shutil.ignore_patterns("*.onnx"))
            source = root / "source"
            source.mkdir()
            names = [
                "slim_frame_encoder_640x640.fp16.onnx",
                "slim_pair_backbone_640x640.fp16.onnx",
                "slim_coarse_640x640_k512.fp16.onnx",
                "slim_refine_640x640.fp16.onnx",
            ]
            payload = b"reference test export\n"
            checksum = hashlib.sha256(payload).hexdigest()
            (root / "models/checksums.sha256").write_text(
                "".join(f"{checksum}  {name}\n" for name in names)
            )
            for name in names[1:]:
                (source / name).write_bytes(payload)
            command = ["bash", str(root / "models/slim/download.sh"), str(source)]
            result = subprocess.run(command, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            for name in names[1:]:
                self.assertEqual((root / "models/slim" / name).read_bytes(), payload)
            (source / names[0]).write_bytes(payload)
            subprocess.run(command, check=True, capture_output=True)
            for name in names:
                self.assertEqual((root / "models/slim" / name).read_bytes(), payload)

    def test_interrupted_download_leaves_no_installed_model(self):
        for family in ("aliked", "superpoint", "slim"):
            with self.subTest(family=family), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                shutil.copytree(MODELS, root / "models", ignore=shutil.ignore_patterns("*.onnx"))
                executable = root / "curl"
                executable.write_text(
                    "#!/usr/bin/env python3\n"
                    "import pathlib, sys\n"
                    "args = sys.argv[1:]\n"
                    "pathlib.Path(args[args.index('-o') + 1]).write_bytes(b'partial')\n"
                    "sys.exit(18)\n"
                )
                executable.chmod(0o755)
                env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"])
                result = subprocess.run(
                    ["bash", str(root / "models" / family / "download.sh")],
                    env=env, capture_output=True, text=True,
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(list((root / "models" / family).glob("*.onnx")), [])
                self.assertEqual(list((root / "models" / family).glob("*.onnx.*")), [])

    def test_retry_checksum_recovery_and_local_install(self):
        payload = b"complete reference model\n"
        checksum = hashlib.sha256(payload).hexdigest()

        class Handler(http.server.BaseHTTPRequestHandler):
            calls = 0

            def do_GET(self):
                Handler.calls += 1
                self.send_response(200)
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload[:4] if Handler.calls == 1 else payload)
                self.close_connection = True

            def log_message(self, *_args):
                pass

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            certificate, key = root / "cert.pem", root / "key.pem"
            subprocess.run(
                ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                 "-keyout", str(key), "-out", str(certificate), "-days", "1",
                 "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(certificate, key)
            server.socket = context.wrap_socket(server.socket, server_side=True)
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                destination = root / "test.onnx"
                destination.write_bytes(b"old truncated model")
                command = ["bash", "-c", 'source "$1"; download_model "$2" "$3" "$4"',
                           "download-test", str(MODELS / "download_common.sh"),
                           f"https://localhost:{server.server_port}/model", str(destination), checksum]
                env = dict(os.environ, CURL_CA_BUNDLE=str(certificate))
                result = subprocess.run(command, env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(destination.read_bytes(), payload)
                self.assertGreaterEqual(Handler.calls, 2)
                calls = Handler.calls
                subprocess.run(command, env=env, check=True, capture_output=True)
                self.assertEqual(Handler.calls, calls)
                command[-1] = "0" * 64
                failed = subprocess.run(command, env=env, capture_output=True)
                self.assertNotEqual(failed.returncode, 0)
                self.assertEqual(destination.read_bytes(), payload)
                self.assertEqual(list(root.glob("test.onnx.*")), [])
                source = root / "local.onnx"
                source.write_bytes(payload)
                command[-3:] = [str(source), str(root / "copy.onnx"), ""]
                subprocess.run(command, env=env, check=True, capture_output=True)
                self.assertEqual((root / "copy.onnx").read_bytes(), payload)
            finally:
                server.shutdown()
                server.server_close()
                thread.join()


if __name__ == "__main__":
    unittest.main()
