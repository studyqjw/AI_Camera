"""Linux integration test. Arguments: native FFmpeg prefix, Annex B fixture."""
import json
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
prefix, sample = (Path(arg).resolve() for arg in sys.argv[1:])
probe = prefix / "bin/ffprobe"


def verify(path, count):
    info = subprocess.check_output([
        probe, "-v", "error", "-select_streams", "v:0", "-show_frames",
        "-show_entries", "frame=key_frame,pts_time,width,height", "-of", "json", path])
    frames = json.loads(info)["frames"]
    assert len(frames) == count and frames[0]["key_frame"] == 1
    for i, frame in enumerate(frames):
        assert (frame["width"], frame["height"]) == (320, 240)
        assert abs(float(frame["pts_time"]) - i / 25) < 1e-5
    print(path.name, count, "frames OK")


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    binary = work / "test"
    subprocess.run(["g++", "-std=c++17", "-I.", "-I", prefix / "include",
                    "tests/Mp4WriterTest.cpp", "recording/Mp4Writer.cpp",
                    "-L", prefix / "lib", "-lavformat", "-lavcodec", "-lavutil",
                    "-pthread", "-lm", "-ldl", "-o", binary], cwd=root, check=True)
    result = subprocess.run([binary, sample], cwd=work)
    assert result.returncode == -signal.SIGKILL
    verify(work / "clip-000001.mp4", 60)
    verify(work / "clip-000002.mp4", 35)
    assert not (work / "interrupted.mp4").exists()
    part = work / "interrupted.mp4.part"
    verify(part, 60)
    original = part.read_bytes()
    for cut, expected in [(0, 60), (100, 30)]:
        source = work / f"cut{cut}.part"
        source.write_bytes(original[:len(original)-cut])
        target = source.with_suffix(".mp4")
        subprocess.run([sys.executable, root / "deploy/recover-mp4.py", source, target], check=True)
        verify(target, expected)
        assert source.read_bytes() == original[:len(original)-cut]
