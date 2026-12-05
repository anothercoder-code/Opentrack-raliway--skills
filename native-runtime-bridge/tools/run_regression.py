"""Run only our offline C tests and bytes-only launcher --check; never invoke --launch."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import re

ROOT = Path(__file__).resolve().parents[1]
APP = Path(os.environ.get("OT_BRIDGE_STOCK_EXE", r"D:\opentrack\OpenTrack.app\OpenTrack.exe"))
EVIDENCE = ROOT.parent / "evidence"


def run(args, expected=0):
    result = subprocess.run(
        [str(x) for x in args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
    )
    assert result.returncode == expected, (args, result.returncode, result.stdout, result.stderr)
    return {
        "args": [str(x) for x in args],
        "exit_code": result.returncode,
        "stdout": result.stdout.strip(),
        "stderr": result.stderr.strip(),
    }


def main():
    launcher = ROOT / "out/ot-runtime-bridge.exe"
    policy = run([ROOT / "out/bridge-policy-tests.exe"])
    adapter = run([ROOT / "out/bridge-adapter-tests.exe"])
    results = [
        policy,
        adapter,
        run([ROOT / "out/bridge-adapter-tests.exe", "--unexpected-thread"], 92),
        run([launcher]),
        run([launcher, "--check", APP]),
        run([launcher, "--attach", "1"], 2),
        run([launcher, "--pid", "1234"], 2),
    ]
    contract = json.loads((ROOT / "contract.json").read_text(encoding="ascii"))
    fake = bytearray(512)
    fake[:2] = b"MZ"
    struct.pack_into("<I", fake, 0x3C, 64)
    fake[64:68] = b"PE\0\0"
    struct.pack_into("<H", fake, 68, 0x14C)
    struct.pack_into("<I", fake, 72, contract["timestamp"])
    struct.pack_into("<H", fake, 88, 0x10B)
    struct.pack_into("<I", fake, 116, contract["image_base"])
    struct.pack_into("<I", fake, 144, contract["image_size"])
    truncated = bytearray(64)
    truncated[:2] = b"MZ"
    struct.pack_into("<I", truncated, 0x3C, 0x100000)
    negative = bytearray(truncated)
    struct.pack_into("<I", negative, 0x3C, 0xFFFFFFFF)
    fixtures = {
        "empty": b"",
        "random": b"not a PE",
        "truncated-mz": truncated,
        "negative-lfanew": negative,
        "valid-header-wrong-hash": fake,
    }
    with tempfile.TemporaryDirectory(prefix="otrb-offline-check-") as temp:
        for name, data in fixtures.items():
            path = Path(temp) / (name + ".bin")
            path.write_bytes(data)
            check = run([launcher, "--check", path], 3)
            check["fixture"] = name
            results.append(check)
        results.append(run([launcher, "--check", Path(temp) / "missing.bin"], 3))

    pytest_result = run(
        [
            sys.executable,
            "-X",
            "utf8",
            "-m",
            "pytest",
            ROOT / "python/tests/test_runtime_bridge_python.py",
            "-q",
        ]
    )
    results.append(pytest_result)
    policy_receipt = json.loads(policy["stdout"])
    adapter_receipt = json.loads(adapter["stdout"])
    python_match = re.search(r"(\d+) passed", pytest_result["stdout"])
    assert python_match, pytest_result

    binaries = []
    for name in (
        "ot-runtime-bridge.dll",
        "ot-runtime-bridge.exe",
        "bridge-policy-tests.exe",
        "bridge-adapter-tests.exe",
    ):
        path = ROOT / "out" / name
        data = path.read_bytes()
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        machine = struct.unpack_from("<H", data, pe + 4)[0]
        assert machine == 0x14C, (name, hex(machine))
        binaries.append(
            {
                "name": name,
                "sha256": hashlib.sha256(data).hexdigest(),
                "machine": "x86",
                "bytes": len(data),
            }
        )

    summary = {
        "schema": 1,
        "status": "static_and_headless_passed_live_pending",
        "version": "0.1.0-alpha",
        "policy_tests": policy_receipt["policy_tests"],
        "adapter_tests": adapter_receipt["adapter_tests"],
        "non_ui_fail_stop_mock_tests": 1,
        "offline_launcher_cases": len(results) - 4,
        "python_tests": int(python_match.group(1)),
        "all_passed": True,
        "original_pe_loaded": False,
        "original_pe_executed": False,
        "opentrack_launched": False,
        "existing_process_attached": False,
        "gui_acceptance": False,
        "native_startup_handshake_verified": False,
        "commercial_exe_included": False,
        "allowlisted_ops": adapter_receipt["allowlisted_ops"],
        "class_contracts": len(contract["classes"]),
        "ivar_contracts": len(contract["ivars"]),
        "method_contracts": len(contract["methods"]),
        "iat_nsrunalertpanel_rva": hex(contract["iat_nsrunalertpanel_rva"]),
        "binaries": binaries,
        "results": results,
        "limitations": [
            "No stock OpenTrack.exe process, OpenStep GUI, WH_GETMESSAGE hook, or native simulation was executed.",
            "Fresh-process launch, Ready/Failed handshake, NSRunAlertPanel IAT interception, and live NSArchiver output remain pending authorized live acceptance.",
            "All adapter tests run against a synthetic x86 Objective-C object graph over a real local Win32 Named Pipe and HWND_MESSAGE UI-thread dispatcher.",
        ],
    }
    EVIDENCE.mkdir(exist_ok=True)
    summary["source_hashes"] = {
        str(path.relative_to(ROOT)).replace("\\", "/"): hashlib.sha256(path.read_bytes()).hexdigest()
        for folder in ("src", "tests", "python/opentrack_runtime_bridge", "python/tests")
        for path in sorted((ROOT / folder).glob("*"))
        if path.is_file() and path.suffix != ".pyc"
    }
    summary["build"] = {
        "compiler": "MSVC x86",
        "flags": "/O2 /MT /W4 /WX /utf-8",
        "windows_sdk": "10.0.26100.0",
        "command": "cmd /c build.cmd",
        "original_pe_execution": False,
    }
    target = EVIDENCE / "native-runtime-bridge-summary.json"
    target.write_text(json.dumps(summary, indent=2) + "\n", encoding="ascii")
    print(
        json.dumps(
            {
                k: summary[k]
                for k in (
                    "status",
                    "policy_tests",
                    "adapter_tests",
                    "offline_launcher_cases",
                    "python_tests",
                    "all_passed",
                    "gui_acceptance",
                )
            }
        )
    )


if __name__ == "__main__":
    main()
