from pathlib import Path
import os
import subprocess
import sys
import tempfile


root = Path(__file__).resolve().parents[2]
config = (root / "config/config.yaml").read_text()
config = config.replace("extractor: none", "extractor: superpoint")
config = config.replace("matcher: slim", "matcher: lightglue")
config = config.replace("SpaceMITExecutionProvider", os.environ.get("KEYPOINT_TEST_PROVIDER", "CPUExecutionProvider"))
config = config.replace("num_threads: 4", "num_threads: 1")
config = config.replace("gim_lightglue_for_superpoint_512_depth9", "lightglue_for_superpoint_512_depth1")
for filename in ("matches.jpg", "keypoints.jpg", "warped_right.jpg"):
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / "superpoint_lightglue"
        output.mkdir()
        (output / filename).mkdir()
        path = Path(directory) / "config.yaml"
        path.write_text(config.replace("output_dir: output", f"output_dir: {directory}"))
        result = subprocess.run([sys.argv[1], str(path)], cwd=root / "cpp",
                                capture_output=True, text=True)
        if result.returncode == 0 or filename not in result.stderr or "Saved to" in result.stdout:
            raise AssertionError(f"Write failure was not reported for {filename}: {result.stdout}\n{result.stderr}")
print("PASS all three visualization write failures")
