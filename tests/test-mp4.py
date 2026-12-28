"""Linux integration test. Arguments: native FFmpeg prefix, Annex B fixture."""
import json
import os
import struct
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
                    "recording/AudioTrack.cpp",
                    "-L", prefix / "lib", "-lavformat", "-lavcodec", "-lavutil",
                    "-pthread", "-lm", "-ldl", "-Wl,--wrap=fstatvfs", "-o", binary], cwd=root, check=True)
    env = os.environ.copy()
    if env.get("V1_TEST_AUDIO"):
        pcm = work / "fixture.raw"
        pcm.write_bytes(b"".join(struct.pack("<hh", 12000 if i%96<48 else -12000,
                                             9000 if i%48<24 else -9000)
                                 for i in range(48000*5)))
        conf = work / "alsa.conf"
        conf.write_text('pcm.fixture { type file slave.pcm { type null } file "/dev/null" '
                        f'infile "{pcm}" format "raw" }}\n')
        env["ALSA_CONFIG_PATH"] = str(conf)
    result = subprocess.run([binary, sample], cwd=work, env=env)
    assert result.returncode == -signal.SIGKILL
    if env.get("V1_TEST_AUDIO"):
        for index, duration in enumerate([1.28, 1.2, 0.2], 1):
            path = work / f"audio-{index:06d}.mp4"
            result = json.loads(subprocess.check_output([
                probe, "-v", "error", "-show_streams", "-show_frames",
                "-show_entries", "stream=codec_name,sample_rate,channels:frame=media_type,pts_time,pkt_size,nb_samples",
                "-of", "json", path]))
            v, a = result["streams"]
            assert v["codec_name"] == "h264" and a["codec_name"] == "aac"
            assert a["sample_rate"] == "48000" and a["channels"] == 2
            audio = [f for f in result["frames"] if f["media_type"] == "audio"]
            video = [f for f in result["frames"] if f["media_type"] == "video"]
            assert float(audio[0]["pts_time"]) == float(video[0]["pts_time"]) == 0
            assert max(int(f["pkt_size"]) for f in audio) > 100
            assert abs(float(video[-1]["pts_time"]) + 0.04 - duration) < 0.001
            seconds = sum(int(f["nb_samples"]) for f in audio) / 48000
            print(path.name, "video", duration, "audio", seconds)
            assert abs(seconds-duration) <= 1024/48000 + 0.0001
        recovered = work / "av-recovered.mp4"
        subprocess.run([sys.executable, root / "deploy/recover-mp4.py", work / "long.mp4",
                        recovered], check=True)
        for path in [work / "long.mp4", recovered]:
            streams = json.loads(subprocess.check_output([
                probe, "-v", "error", "-count_frames", "-show_entries",
                "stream=codec_name,nb_read_frames,duration", "-of", "json", path]))["streams"]
            v, a = streams
            assert int(v["nb_read_frames"]) == 65 and int(a["nb_read_frames"]) > 100
            print(path.name, v["duration"], a["duration"])
            assert abs(float(v["duration"])-float(a["duration"])) < 0.025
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
