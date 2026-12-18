"""
@file renode_runner.py
@brief Run Matter Renode demo flows, sanity tests, and manual provisioning sessions.

Runs demo_flows.yaml and sanity_flows.yaml steps after commissioning, against the bundled
linux-booted-thread checkpoint. Both files share the step keys below.

Step keys:
  command        hub shell command. {var} expands extracted values
  uart: soc      send command to the Matter SoC CLI instead. expect is the prompt to wait for
  expect         regex the output must match
  expect_status  status substring. when set, no other check applies
  value          checks on the read attribute value: min, max, equals, not_equals.
                 null passes min/max.
  list           checks for a list attribute; contains requires specific integer entries
  extract        {var: regex}; group 1 is stored for later steps
  retries        extra attempts, one simulated second apart, when a check fails
  skip_unless    an unmet requirement on a successful read skips the test
"""

from __future__ import annotations

import multiprocessing
import os
import re
import sys
import tempfile
import time
from collections.abc import Iterator, Sequence
from contextlib import closing, contextmanager
from pathlib import Path
from typing import Any, NoReturn

from renode_config import DEMO_FLOWS, SANITY_COMMISSION_TEST, SANITY_FLOWS

import matter_sim
from matter_sim import (
    DEFAULT_BUNDLE,
    DEFAULT_LOG_DIR,
    DEFAULT_UART_TIMEOUT_S,
    MatterSim,
    finish_renode_log,
    run_shell,
)

import test_lib

NODE_ID = 101
PASSCODE = "20202021"
DISCRIMINATOR = "3840"
COMMISSION_TIMEOUT_S = 1200
STEP_TIMEOUT_S = 300
_SKIPPED_EXIT = 2

_TOO = re.compile(r"(?:\[TOO\]|CHIP:TOO:)(.*)$")
_LABELED = re.compile(r"^([A-Za-z]\w*):\s*(.*)$")
_LIST_ENTRY = re.compile(r"^\[\d+\]:\s*(-?\d+)\b")
_ATTRIBUTE_HEADER = re.compile(r"^Endpoint:.*\bAttribute\b")
_ELAPSED_HMS = re.compile(r"(\d+):(\d+):([\d.]+)")


class SanitySkip(Exception):
    """A test precondition is not met, as with pytest.skip in UTF."""


class _RequirementMismatch(RuntimeError):
    """A value or list was parsed but did not meet the requirement."""


def _hms_seconds(text: str) -> float | None:
    match = _ELAPSED_HMS.search(text)
    if not match:
        return None
    hours, minutes, seconds = match.groups()
    return int(hours) * 3600 + int(minutes) * 60 + float(seconds)


def _mark_runtime() -> tuple[float, float, str] | None:
    """Virtual seconds, host seconds, and Renode cumulative load from mark_test_runtime.

    The helper only debug-prints, so the formatted text is captured here. Time fields
    are subtracted by the caller. Cumulative load is Renode's value, not a delta.
    A parse failure prints that text and returns None.
    """
    captured: list[str] = []
    previous_print = getattr(test_lib, "debug_print", None)

    def _capture(message: str, end: str | None = None) -> None:
        captured.append(message)

    try:
        test_lib.execute_monitor_command('mach set "matter_hub"')
        if previous_print is None or not hasattr(test_lib, "mark_test_runtime"):
            print("Timing: mark_test_runtime unavailable", flush=True)
            return None
        test_lib.debug_print = _capture
        test_lib.mark_test_runtime()
    except Exception as exc:
        print(f"Timing: mark_test_runtime failed ({exc})", flush=True)
        return None
    finally:
        if previous_print is not None:
            test_lib.debug_print = previous_print

    text = captured[-1] if captured else ""
    virtual = host = None
    cumulative_load = None
    for line in text.splitlines():
        if "Elapsed Virtual Time:" in line:
            virtual = _hms_seconds(line)
        elif "Elapsed Host Time:" in line:
            host = _hms_seconds(line)
        elif "Cumulative load:" in line:
            cumulative_load = line.split(":", 1)[1].strip()
    if virtual is None or host is None or not cumulative_load:
        print("Timing: could not parse mark_test_runtime output:", flush=True)
        print(text or "(empty)", flush=True)
        return None
    return virtual, host, cumulative_load


def _print_runtime_delta(
    before: tuple[float, float, str] | None,
    after: tuple[float, float, str] | None,
    wall_s: float,
) -> None:
    if before is None or after is None:
        print(f"Timing: wall={wall_s:.3f}s", flush=True)
        return
    virtual_s = after[0] - before[0]
    host_s = after[1] - before[1]
    print(
        f"Timing: virtual={virtual_s:.3f}s host={host_s:.3f}s wall={wall_s:.3f}s "
        f"cumulative_load={after[2]}",
        flush=True,
    )


def _timed_shell(hub: object, command: str, timeout_s: float) -> tuple[int, str]:
    before = _mark_runtime()
    print(f"Running: {command}")
    wall_start = time.perf_counter()
    rc, report = run_shell(hub, command, timeout_s)
    wall_s = time.perf_counter() - wall_start
    _print_runtime_delta(before, _mark_runtime(), wall_s)
    return rc, report


def _commission(hub: object, node_id: int, timeout_s: float = COMMISSION_TIMEOUT_S) -> None:
    pair_cmd = (
        f"chip-tool pairing ble-thread {node_id} "
        f'"hex:$(cat /tmp/thread-dataset.hex)" {PASSCODE} {DISCRIMINATOR}'
    )
    pair_rc, pair_out = _timed_shell(hub, pair_cmd, timeout_s)
    if pair_rc != 0:
        raise RuntimeError(f"commissioning node {node_id} failed (rc={pair_rc})\n{pair_out[-2000:]}")


def _attach_and_commission(sim: MatterSim, hub: object, board: str, elf: Path, node_id: int) -> object:
    sim.attach_matter_soc(board, elf)
    soc = sim.soc_uart()
    _commission(hub, node_id)
    return soc


def _run_logged(hub: object, command: str) -> tuple[int, str]:
    rc, report = _timed_shell(hub, command, STEP_TIMEOUT_S)
    report = re.sub(r"\x1b\[[0-9;]*m", "", report)
    return rc, re.sub(r"(?m)^\[host: [^\r\n]*?\] ", "", report)


@contextmanager
def _thread_session(
    *,
    socket_consoles: bool,
    checkpoint: Path | None = None,
    timeout_s: float = DEFAULT_UART_TIMEOUT_S,
) -> Iterator[tuple[MatterSim, object]]:
    with closing(MatterSim(DEFAULT_BUNDLE, socket_consoles=socket_consoles)) as sim:
        sim.load_thread_checkpoint(checkpoint=checkpoint)
        hub = sim.hub_uart(timeout_s)
        test_lib.write_line(hub, "")
        if test_lib.wait_for(hub, r"#\s*$", timeout=timeout_s) is None:
            report = str(hub.GetReport())
            raise RuntimeError(f"hub shell did not become ready\n{report[-2000:]}")
        yield sim, hub


def _expand(text: str, ctx: dict[str, str]) -> str:
    """Substitute {var} placeholders. JSON braces in commands are left alone."""
    def substitute(match: re.Match[str]) -> str:
        if match.group(1) not in ctx:
            raise RuntimeError(f"missing flow variable {match.group(1)!r} in {text!r}")
        return ctx[match.group(1)]

    return re.sub(r"\{(\w+)\}", substitute, text)


def _payload(report: str) -> list[str]:
    """chip-tool [TOO] log payloads, without timestamps or indentation."""
    lines = []
    for line in report.splitlines():
        if (match := _TOO.search(line)) and (payload := match.group(1).strip()):
            lines.append(payload)
    return lines


def _attribute_value(report: str) -> tuple[str, str]:
    """Label and value of the attribute logged after the read report header."""
    lines = _payload(report)
    for header, line in zip(lines, lines[1:]):
        if _ATTRIBUTE_HEADER.match(header) and (match := _LABELED.match(line)):
            return match.group(1), match.group(2).strip()
    raise RuntimeError(f"attribute value not found\n{report[-2000:]}")


def _check_value(label: str, value: str, spec: dict[str, Any], ctx: dict[str, str]) -> None:
    def fail(reason: str) -> NoReturn:
        raise RuntimeError(f"{label}: {value!r} {reason}")

    if "equals" in spec and value != (expected := _expand(str(spec["equals"]), ctx)):
        raise _RequirementMismatch(f"{label}: {value!r} is not {expected!r}")
    if "not_equals" in spec and value == _expand(str(spec["not_equals"]), ctx):
        fail(f"is still {value!r}")
    if value != "null" and ("min" in spec or "max" in spec):
        try:
            number = int(value, 16) if value.lower().startswith("0x") else int(value)
        except ValueError:
            fail("is not an integer")
        if not spec.get("min", number) <= number <= spec.get("max", number):
            fail(f"is outside [{spec.get('min')}, {spec.get('max')}]")


def _check_list(report: str, spec: dict[str, Any]) -> None:
    label, value = _attribute_value(report)
    if not (count_match := re.fullmatch(r"(\d+) entries", value)):
        raise RuntimeError(f"{label} is not a list: {value!r}")
    if "contains" not in spec:
        return

    count = int(count_match.group(1))
    entries = [int(match.group(1)) for line in _payload(report) if (match := _LIST_ENTRY.match(line))]
    if len(entries) != count:
        raise RuntimeError(f"{label}: parsed {len(entries)} of {count} entries\n{report[-2000:]}")
    if missing := set(spec["contains"]) - set(entries):
        raise _RequirementMismatch(f"{label} is missing {sorted(missing)}: {entries}")


def _check_step(step: dict[str, Any], rc: int, report: str, ctx: dict[str, str]) -> None:
    if expect_status := step.get("expect_status"):
        if not re.search(re.escape(expect_status), report, re.I):
            raise RuntimeError(f"expected status {expect_status!r} in output\n{report[-2000:]}")
        return

    if rc != 0 and (step.get("skip_unless") or "status = 0x00 (SUCCESS)" not in report):
        raise RuntimeError(f"command failed with exit code {rc}\n{report[-2000:]}")

    if (expect := step.get("expect")) and not re.search(expect, report):
        raise RuntimeError(f"pattern {expect!r} not found\n{report[-2000:]}")
    if "value" in step:
        _check_value(*_attribute_value(report), step["value"], ctx)
    if "list" in step:
        _check_list(report, step["list"])
    for key, pattern in step.get("extract", {}).items():
        if not (match := re.search(pattern, report, re.DOTALL)):
            raise RuntimeError(f"extract {key!r} failed for pattern {pattern!r}\n{report[-2000:]}")
        ctx[key] = match.group(1).strip()


def _run_soc_step(step: dict[str, Any], soc: object | None) -> None:
    if soc is None:
        raise RuntimeError("flow has no SoC UART")
    command = step["command"]
    expect = step.get("expect", r"chip>\s*$|>\s*$")
    before = _mark_runtime()
    print(f"SoC command: {command}")
    wall_start = time.perf_counter()
    test_lib.write_line(soc, command)
    matched = test_lib.wait_for(soc, expect, timeout=STEP_TIMEOUT_S)
    _print_runtime_delta(before, _mark_runtime(), time.perf_counter() - wall_start)
    if matched is None:
        report = str(soc.GetReport())
        raise RuntimeError(f"SoC command {command!r} timed out waiting for {expect!r}\n{report[-2000:]}")


def _run_step(step: dict[str, Any], hub: object, soc: object | None, ctx: dict[str, str]) -> None:
    if step.get("uart") == "soc":
        _run_soc_step(step, soc)
        return

    command = _expand(step["command"], ctx)
    attempts = 1 + step.get("retries", 0)
    for attempt in range(1, attempts + 1):
        rc, report = _run_logged(hub, command)
        try:
            _check_step(step, rc, report, ctx)
            return
        except RuntimeError as exc:
            reason = str(exc).splitlines()[0]
            if attempt < attempts:
                print(f"Retrying: {reason}")
                test_lib.delay(1)
                continue
            if step.get("skip_unless") and isinstance(exc, _RequirementMismatch):
                raise SanitySkip(reason) from exc
            raise


def _run_flow(steps: list[dict[str, Any]], hub: object, soc: object | None = None) -> None:
    """Run flow steps in order. Raises SanitySkip when a ``skip_unless`` precondition fails."""
    ctx: dict[str, str] = {}
    for step in steps:
        _run_step(step, hub, soc, ctx)


def run_demo(
    elf: Path,
    app: str | None,
    *,
    extra_elf: Path | None = None,
    board: str,
    interactive: bool = False,
) -> None:
    """Commission, then run the demo flow or an interactive hub session."""
    elf = elf.resolve()
    flow = DEMO_FLOWS[app] if app else None
    if flow is None and not interactive:
        raise ValueError("nothing to run: pass --app or --interactive")

    dual = bool(flow and flow.get("extra_app"))
    if dual and extra_elf is None:
        raise ValueError(f"{app} requires its companion ELF ({flow['extra_app']})")
    if extra_elf is not None and not dual:
        raise ValueError("companion ELF supplied for an app without a companion")

    with _thread_session(socket_consoles=interactive) as (sim, hub):
        if dual:
            # Both ELFs use the same commissioning identity. Pair the light
            # before attaching the switch so discovery has a single candidate.
            sim.attach_matter_soc(
                board, extra_elf.resolve(), machine_name="matter_soc_light", cli_port=3453
            )
            sim.soc_uart(machine_name="matter_soc_light")
            _commission(hub, int(flow["light_node"]))

        node_id = int(flow["switch_node"]) if dual else NODE_ID
        soc = _attach_and_commission(sim, hub, board, elf, node_id)

        if interactive:
            print("Device commissioned. Enter hub shell commands. exit, Ctrl-D, or Ctrl-C to close.")
            matter_sim.interactive_hub(hub, STEP_TIMEOUT_S)
        else:
            _run_flow(flow["steps"], hub, soc)


def run_provision(
    matter_elf: Path,
    nvm3_hex: Path,
    *,
    board: str = "brd4187c",
    provision_image: Path | None = None,
    timeout: float = DEFAULT_UART_TIMEOUT_S,
) -> None:
    """Mount provisioning tools and open the hub prompt with an uncommissioned SoC."""
    with _thread_session(socket_consoles=True, timeout_s=timeout) as (sim, hub):
        sim.attach_provision_image(provision_image)
        sim.mount_provision(hub, timeout)

        sim.pause()
        sim.attach_matter_soc(board, matter_elf, extra_hex=nvm3_hex)
        sim.soc_uart(timeout)
        sim.start()
        print(
            "Manual provisioning session, device has not been commissioned.\n"
            "Wait for provisioning readiness and read the BLE address from the SoC UART log.\n"
            "Enter non-interactive guest shell commands. exit, Ctrl-D or Ctrl-C closes."
        )
        matter_sim.interactive_hub(hub, timeout)


def run_sanity_commission(elf: Path, *, board: str, save_path: Path) -> None:
    """Commission, run the commission sanity flow, and save a commissioned checkpoint."""
    save_path = save_path.resolve()
    with _thread_session(socket_consoles=False) as (sim, hub):
        _attach_and_commission(sim, hub, board, elf.resolve(), NODE_ID)
        _run_flow(SANITY_FLOWS[SANITY_COMMISSION_TEST]["steps"], hub)
        save_path.parent.mkdir(parents=True, exist_ok=True)
        sim.save(save_path)
        print(f"Saved commissioned checkpoint: {save_path}")


def _run_sanity_test(name: str, checkpoint: Path) -> None:
    """Restore the commissioned checkpoint and run one sanity flow. Exit code reports the result."""
    os.environ["RENODE_LOG_FILE"] = str((DEFAULT_LOG_DIR / f"{name}.log").resolve())
    try:
        with _thread_session(socket_consoles=False, checkpoint=checkpoint) as (sim, hub):
            sim.soc_uart()
            _run_flow(SANITY_FLOWS[name]["steps"], hub)
    except SanitySkip as exc:
        finish_renode_log(ok=True)
        print(f"Sanity test {name} skipped: {exc}", flush=True)
        sys.exit(_SKIPPED_EXIT)
    except Exception as exc:
        print(f"Sanity test {name} failed: {exc}", file=sys.stderr, flush=True)
        finish_renode_log(ok=False)
        sys.exit(1)
    finish_renode_log(ok=True)
    print(f"Sanity test {name} passed", flush=True)


def run_sanity_tests(
    names: Sequence[str],
    *,
    checkpoint: Path | None = None,
    elf: Path | None = None,
    board: str | None = None,
    save_path: Path | None = None,
) -> list[str]:
    """Run sanity flows, each from a fresh restore of a commissioned checkpoint.

    Without ``checkpoint``, commission ``elf`` first and keep the checkpoint at
    ``save_path`` (or a temporary file). Returns the names of failed tests;
    tests skipped on an unmet precondition are not failures.
    """
    with tempfile.TemporaryDirectory() as tmp:
        if checkpoint is None:
            checkpoint = save_path or Path(tmp) / "commissioned.save"
            run_sanity_commission(elf, board=board, save_path=checkpoint)

        # Renode cannot load a second emulation in one process, so each test gets its own.
        spawn = multiprocessing.get_context("spawn")
        failed = []
        for name in names:
            print(f"=== Sanity test {name}", flush=True)
            process = spawn.Process(target=_run_sanity_test, args=(name, checkpoint))
            process.start()
            process.join()
            if process.exitcode not in (0, _SKIPPED_EXIT):
                print(f"Sanity test {name} failed (exit code {process.exitcode})", file=sys.stderr)
                failed.append(name)

    return failed
