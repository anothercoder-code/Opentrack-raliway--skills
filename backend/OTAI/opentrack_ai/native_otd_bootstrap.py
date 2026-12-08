"""Startup settings and readiness receipt for an owned native OTD replay."""

from dataclasses import dataclass
import json
import os
from pathlib import Path
import subprocess
from time import monotonic, sleep

from .native_otd import OTDClient, OTDProtocolError


@dataclass(frozen=True)
class OTDLaunchSettings:
    """Values for the stock Foundation process's volatile argument domain."""

    server_port: int
    callback_port: int

    def __post_init__(self):
        for port in (self.server_port, self.callback_port):
            if type(port) is not int or not 1 <= port <= 65535:
                raise ValueError("Select an explicit TCP port from 1 through 65535")
        if self.server_port == self.callback_port:
            raise ValueError("The original command listener and callback recorder need different ports")

    def argument_domain(self) -> dict[str, str]:
        # The stock Foundation.dll assigns -Key Value pairs to NSArgumentDomain.
        # Plain SOAP is stock mode 1, as is external dispatching.
        return {
            "OT_PSMServerPort": str(self.server_port),
            "OT_PSMKeepConnection": "NO",
            "OT_OTDPort": str(self.callback_port),
            "OT_OTDHostName": "127.0.0.1",
            "OT_OTDUseOTD": "YES",
            "OT_OTDUseConsole": "YES",
            "OT_OTDUsePing": "NO",
            "OT_OTDUseSimulationMessages": "YES",
            "OT_OTDUseTrainMessages": "YES",
            "OT_OTDUseTimetableMessages": "YES",
            "OT_OTDUseRouteMessages": "YES",
            "OT_OTDUseInfraPartMessages": "YES",
            "OT_OTDSoapCommunicationMode": "1",
            "OT_OTDRouteReservationMode": "1",
        }


def _listener_rows(port: int) -> list[dict]:
    shell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    command = (
        "[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); "
        f"$rows = @(Get-NetTCPConnection -State Listen -LocalPort {port} "
        "-ErrorAction SilentlyContinue | Select-Object LocalAddress,OwningProcess); "
        "ConvertTo-Json -InputObject $rows -Compress"
    )
    try:
        result = subprocess.run(
            [str(shell), "-NoProfile", "-NonInteractive", "-Command", command],
            check=True, capture_output=True, encoding="utf-8", timeout=8,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        rows = json.loads(result.stdout)
    except (OSError, subprocess.SubprocessError, UnicodeError, json.JSONDecodeError) as exc:
        raise OTDProtocolError("Cannot read local original OTD listener ownership") from exc
    if not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows):
        raise OTDProtocolError("Unexpected local listener inventory")
    return rows


def wait_for_otd_ready(
    data_root: Path, settings: OTDLaunchSettings, original_pid: int, *, wait_s: float = 25.0,
    exchange_recorder=None,
) -> tuple[OTDClient, dict]:
    """Wait for the owned process's loopback-only listener and verify the stock SOAP handshake.

    Pass ``exchange_recorder`` to seal every handshake request and reply, including
    failed attempts while the original listener starts.
    """
    if os.name != "nt":
        raise OTDProtocolError("The original OTD launcher requires Windows")
    if type(wait_s) not in (int, float) or not 0 < wait_s <= 60:
        raise ValueError("Set a positive OTD startup deadline of at most 60 seconds")
    client = OTDClient(data_root, settings.server_port, original_pid, isolated_test_network=True,
                       exchange_recorder=exchange_recorder)
    expected = [{"LocalAddress": "127.0.0.1", "OwningProcess": original_pid}]
    deadline = monotonic() + wait_s
    handshake_error = None
    while monotonic() < deadline:
        rows = _listener_rows(settings.server_port)
        if rows:
            if rows != expected:
                raise OTDProtocolError("OTD command port must belong solely to the owned IPv4 loopback listener")
            try:
                version = client.version()
                watchdog = client.watchdog(48)
            except OTDProtocolError as exc:
                handshake_error = exc
            else:
                if _listener_rows(settings.server_port) != expected:
                    raise OTDProtocolError("The owned OTD listener changed during the SOAP handshake")
                return client, {
                    "listener": {"host": "127.0.0.1", "port": settings.server_port, "pid": original_pid},
                    "callback_target": {"host": "127.0.0.1", "port": settings.callback_port},
                    "argument_domain": settings.argument_domain(),
                    "original_soap_version": version,
                    "watchdog_request": 48,
                    "watchdog_response": watchdog,
                }
        sleep(0.2)
    raise OTDProtocolError(
        "The owned loopback OTD listener did not complete the stock SOAP handshake"
        if handshake_error
        else "The owned loopback OTD listener did not start. Verify original startup and OTD entitlement."
    ) from handshake_error
