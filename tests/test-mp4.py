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
                    "tests/Mp4WriterTest.cpp", "recording/Mp4Writer.cpp", "recording/SegmentStorage.cpp",
                    "-L", prefix / "lib", "-lavformat", "-lavcodec", "-lavutil",
                    "-pthread", "-lm", "-ldl", "-Wl,--wrap=fstatvfs", "-o", binary], cwd=root, check=True)
    result = subprocess.run([binary, sample], cwd=work)
    assert result.returncode == -signal.SIGKILL
    verify(work / "clip-000001.mp4", 60)
    verify(work / "clip-000002.mp4", 35)
    assert (work / "loop-000001.mp4").read_text() == "untagged"
    assert (work / "loop-000002.mp4.part").read_text() == "partial"
    assert not (work / "loop-000003.mp4").exists()
    assert not (work / "loop-000004.mp4").exists()
    verify(work / "loop-000005.mp4", 5)
    verify(work / "loop-000006.mp4", 15)
    assert not (work / "loop-000007.mp4.part").exists()
    assert not (work / "pressure-000001.mp4").exists()
    verify(work / "pressure-000002.mp4", 5)
    verify(work / "pressure-000003.mp4", 10)
    # IDR at 30, trigger at 65, retrigger at 85, post-roll ends at 115.
    verify(work / "event-000001.mp4", 85)
    assert not (work / "event-000002.mp4").exists()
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
