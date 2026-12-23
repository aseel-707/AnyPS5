import subprocess
import sys
import tempfile
from pathlib import Path


def check(program, run, expected):
    result = subprocess.run([program, "metadata-startup-probe"], cwd=run, capture_output=True, check=True)
    lines = result.stderr.decode("utf-8", "replace").splitlines()
    messages = [line for line in lines if line.startswith("[app-metadata] ")]
    marker = lines.index("[test] entered main")
    if expected is None:
        if messages:
            raise AssertionError(f"unexpected startup diagnostic: {messages}")
    elif len(messages) != 1 or expected not in messages[0] or lines.index(messages[0]) >= marker:
        raise AssertionError(f"expected one {expected!r} diagnostic before main; stderr={lines!r}")


def main():
    program = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory() as temp:
        run = Path(temp)
        check(program, run, None)
        metadata = run / "app0" / "sce_sys"
        metadata.mkdir(parents=True)
        check(program, run, "app0/sce_sys/param.json and app0/sce_sys/param.sfo are missing")
        param = metadata / "param.json"
        param.write_text('{"titleId":"PPSA00000"}', encoding="utf-8")
        check(program, run, "param.json is missing localizedParameters")
        param.write_text('{"titleId":"PPSA00000","localizedParameters":{"en-US":{"titleName":"Fixture"}}}', encoding="utf-8")
        check(program, run, None)
        param.unlink()
        subprocess.run([program, "metadata-startup-write-sfo"], cwd=run, capture_output=True, check=True)
        check(program, run, None)
        param.write_text("{", encoding="utf-8")
        check(program, run, "unexpected end of param.json")
        param.unlink()
        (metadata / "param.sfo").write_bytes(b"invalid")
        check(program, run, "param.sfo")


if __name__ == "__main__":
    main()
