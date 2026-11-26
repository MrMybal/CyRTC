"""Run the native capture test against an isolated, synthetic PipeWire graph."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable")
    args = parser.parse_args()
    config_path = Path("/usr/share/pipewire/pipewire.conf")
    if not config_path.is_file():
        print("SKIP: PipeWire daemon configuration is unavailable")
        return 77
    plugin = subprocess.run(["pkg-config", "--variable=plugindir", "libspa-0.2"],
                            capture_output=True, text=True, timeout=2)
    if not (Path(plugin.stdout.strip()) / "videotestsrc/libspa-videotestsrc.so").is_file():
        print("SKIP: the SPA videotestsrc module is unavailable")
        return 77
    with tempfile.TemporaryDirectory(prefix="cyrtc-pw-") as temporary:
        root = Path(temporary)
        env = os.environ.copy()
        env["XDG_RUNTIME_DIR"] = temporary
        env["PIPEWIRE_RUNTIME_DIR"] = temporary
        env["PIPEWIRE_REMOTE"] = "pipewire-0"
        config = config_path.read_text().replace("#videotestsrc", "videotestsrc")
        config += """
context.objects = [
    { factory = spa-node-factory args = {
        factory.name = videotestsrc
        node.name = CyRTC-Test-Video
        node.description = CyRTC-Test-Video
        media.class = Video/Source
        node.driver = true
        "Spa:Pod:Object:Param:Props:live" = true
        "Spa:Pod:Object:Param:Props:patternType" = 1
    } }
]
"""
        (root / "pipewire.conf").write_text(config)
        daemon = None
        capture = None
        with (root / "daemon.log").open("w+") as daemon_log, (root / "capture.log").open("w+") as capture_log:
            try:
                daemon = subprocess.Popen(["pipewire", "-c", str(root / "pipewire.conf")], env=env,
                                          stdout=daemon_log, stderr=subprocess.STDOUT)
                deadline = time.monotonic() + 5
                node = None
                while time.monotonic() < deadline and daemon.poll() is None:
                    if (root / "pipewire-0").exists():
                        dump = subprocess.run(["pw-dump"], env=env, capture_output=True, text=True, timeout=2)
                        if dump.returncode == 0:
                            for item in json.loads(dump.stdout):
                                if item.get("info", {}).get("props", {}).get("node.name") == "CyRTC-Test-Video":
                                    node = item["id"]
                                    break
                        if node is not None:
                            break
                    time.sleep(0.05)
                if node is None:
                    raise RuntimeError("synthetic PipeWire source failed to initialize")
                capture = subprocess.Popen([args.executable, str(root / "pipewire-0"), str(node)], env=env,
                                           stdout=capture_log, stderr=subprocess.STDOUT)
                # An isolated graph has no session manager to create links. Connect only the test
                # node and the test consumer, without touching the user's real PipeWire session.
                deadline = time.monotonic() + 5
                linked = False
                while time.monotonic() < deadline and capture.poll() is None:
                    outputs = subprocess.run(["pw-link", "-o"], env=env, capture_output=True, text=True, timeout=2)
                    inputs = subprocess.run(["pw-link", "-i"], env=env, capture_output=True, text=True, timeout=2)
                    out = [p.strip() for p in outputs.stdout.splitlines() if "CyRTC-Test-Video:" in p]
                    consumer = Path(args.executable).name + ":"
                    into = [p.strip() for p in inputs.stdout.splitlines() if consumer in p]
                    if out and into:
                        result = subprocess.run(["pw-link", out[0], into[0]], env=env,
                                                capture_output=True, text=True, timeout=2)
                        if result.returncode != 0:
                            raise RuntimeError(result.stderr)
                        linked = True
                        break
                    time.sleep(0.05)
                if not linked:
                    raise RuntimeError("synthetic capture ports did not appear: outputs=" + outputs.stdout +
                                       " inputs=" + inputs.stdout)
                code = capture.wait(timeout=15)
                capture_log.seek(0)
                print(capture_log.read())
                if code != 0:
                    dump = subprocess.run(["pw-dump"], env=env, capture_output=True, text=True, timeout=2)
                    if dump.returncode == 0:
                        for item in json.loads(dump.stdout):
                            if item.get("type", "").endswith((":Node", ":Link")):
                                print(json.dumps(item))
                    daemon_log.seek(0)
                    print(daemon_log.read())
                return code
            except (RuntimeError, subprocess.TimeoutExpired) as error:
                print(error)
                for label, stream in [("daemon", daemon_log), ("capture", capture_log)]:
                    stream.flush()
                    stream.seek(0)
                    print(label, stream.read())
                return 1
            finally:
                for process in [capture, daemon]:
                    if process is not None and process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(timeout=3)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait()


if __name__ == "__main__":
    raise SystemExit(main())
