#!/usr/bin/env python3
"""
@file renode_test.py
@brief Matter Renode test CLI (CI and local): demo flows, sanity tests, interactive hub commands.

Entry point for demo tests, sanity tests, commissioned interactive sessions, and manual provisioning.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from matter_sim import finish_renode_log
from renode_config import DEMO_APPS, EXTRA_DEMO_APP, SANITY_TESTS


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Matter Renode tests",
    )
    firmware = parser.add_argument_group("Firmware")
    firmware.add_argument("--matter-elf", type=Path)
    firmware.add_argument("--board", help="SoC board repl name, e.g. brd4187c")

    demo = parser.add_argument_group("Demo and interactive mode")
    demo.add_argument(
        "--app",
        choices=DEMO_APPS,
        help="Run post-commission steps from demo_flows.yaml",
    )
    demo.add_argument(
        "--extra-elf",
        default="",
        metavar="PATH",
        help="Second SoC ELF (required when --app has a paired demo binary)",
    )
    demo.add_argument(
        "--interactive",
        action="store_true",
        help="Commission, then open a hub command prompt instead of running demo steps",
    )

    provision = parser.add_argument_group("Provisioning")
    provision.add_argument(
        "--provision", action="store_true",
        help="Open a provisioning prompt before commissioning (requires --nvm3-hex)",
    )
    provision.add_argument("--nvm3-hex", type=Path, help="Initial NVM3 image for --provision")
    provision.add_argument("--provision-image", type=Path, help="Override the provisioning disk")

    sanity = parser.add_argument_group("Sanity tests")
    sanity.add_argument(
        "--sanity-commission",
        action="store_true",
        help="Commission lighting app, run test_tc_commission, and save the checkpoint to --save",
    )
    sanity.add_argument(
        "--sanity-test",
        nargs="*",
        choices=SANITY_TESTS,
        metavar="TEST",
        help="Run sanity tests from sanity_flows.yaml, all of them when no TEST is given. "
        "Restores --checkpoint, or commissions --matter-elf first",
    )
    sanity.add_argument("--checkpoint", type=Path, help="Commissioned checkpoint for --sanity-test")
    sanity.add_argument("--save", type=Path, help="Where to keep the commissioned checkpoint")
    args = parser.parse_args()
    _validate_args(parser, args)
    return args


def _existing_file(parser: argparse.ArgumentParser, option: str, path: Path) -> Path:
    path = path.resolve()
    if not path.is_file():
        parser.error(f"{option}: file not found: {path}")
    return path


def _validate_sanity_options(parser: argparse.ArgumentParser, args: argparse.Namespace) -> None:
    if args.app or args.extra_elf or args.interactive or args.provision:
        parser.error("sanity modes cannot combine with --app, --extra-elf, --interactive, or --provision")
    if args.sanity_commission and args.sanity_test is not None:
        parser.error("--sanity-test with --matter-elf already commissions, drop --sanity-commission")
    if args.checkpoint is not None and (args.sanity_commission or args.matter_elf or args.save):
        parser.error("--checkpoint cannot combine with --sanity-commission, --matter-elf, or --save")
    if args.checkpoint is not None:
        return
    if args.matter_elf is None or args.board is None:
        parser.error("sanity modes require --matter-elf and --board, or --sanity-test with --checkpoint")
    if args.sanity_commission and args.save is None:
        parser.error("--sanity-commission requires --save")


def _validate_provision_options(parser: argparse.ArgumentParser, args: argparse.Namespace) -> None:
    if not args.provision and (args.nvm3_hex is not None or args.provision_image is not None):
        parser.error("--nvm3-hex and --provision-image require --provision")
    if not args.provision:
        return
    if args.app or args.extra_elf or args.interactive:
        parser.error("--provision cannot be combined with --app, --extra-elf, or --interactive")
    if args.nvm3_hex is None:
        parser.error("--provision requires --nvm3-hex")
    if not sys.stdin.isatty():
        parser.error("manual provisioning requires an interactive terminal")


def _validate_args(parser: argparse.ArgumentParser, args: argparse.Namespace) -> None:
    sanity_mode = args.sanity_commission or args.sanity_test is not None
    if sanity_mode:
        _validate_sanity_options(parser, args)
    elif args.checkpoint is not None or args.save is not None:
        parser.error("--checkpoint and --save require --sanity-commission or --sanity-test")
    _validate_provision_options(parser, args)

    for name in ("matter_elf", "nvm3_hex", "provision_image", "checkpoint"):
        path = getattr(args, name)
        if path is None:
            continue
        option = "--" + name.replace("_", "-")
        setattr(args, name, _existing_file(parser, option, path))

    if not (sanity_mode or args.app or args.interactive or args.provision):
        parser.error("specify --app, --interactive, --provision, --sanity-commission, or --sanity-test")
    if not sanity_mode and (args.matter_elf is None or args.board is None):
        parser.error("demo and provision modes require --matter-elf and --board")

    extra_elf: Path | None = None
    if args.extra_elf.strip():
        extra_elf = _existing_file(parser, "--extra-elf", Path(args.extra_elf))
    app = args.app
    if app in EXTRA_DEMO_APP and extra_elf is None:
        parser.error(f"{app} requires --extra-elf ({EXTRA_DEMO_APP[app]})")
    if extra_elf is not None and app not in EXTRA_DEMO_APP:
        parser.error("--extra-elf requires a dual-device --app")
    args.extra_elf = extra_elf


def main() -> int:
    args = _parse_args()
    if args.sanity_commission:
        mode = "Sanity commission"
    elif args.sanity_test is not None:
        sanity_tests = args.sanity_test or list(SANITY_TESTS)
        mode = "Sanity tests"
    elif args.provision:
        mode = "Provisioning session"
    else:
        mode = f"Demo session for {args.app or 'custom'}"

    try:
        if args.sanity_commission:
            from renode_runner import run_sanity_commission

            run_sanity_commission(args.matter_elf, board=args.board, save_path=args.save)
        elif args.sanity_test is not None:
            from renode_runner import run_sanity_tests

            failed = run_sanity_tests(
                sanity_tests, checkpoint=args.checkpoint, elf=args.matter_elf,
                board=args.board, save_path=args.save,
            )
            if failed:
                raise RuntimeError(", ".join(failed))
        elif args.provision:
            from renode_runner import run_provision

            run_provision(
                args.matter_elf, args.nvm3_hex, board=args.board,
                provision_image=args.provision_image,
            )
        else:
            from renode_runner import run_demo

            run_demo(
                args.matter_elf,
                args.app,
                extra_elf=args.extra_elf,
                board=args.board,
                interactive=args.interactive,
            )
    except KeyboardInterrupt:
        return 130
    except Exception as exc:
        print(f"{mode} failed: {exc}", file=sys.stderr)
        if args.sanity_test is None:
            finish_renode_log(ok=False)
        return 1

    finish_renode_log(ok=True)
    result = "completed" if args.provision else "succeeded"
    print(f"{mode} {result}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
