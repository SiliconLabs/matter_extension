#!/usr/bin/env python3
"""
@file delete_bundle_versions.py
@brief Delete GHCR bundle versions by PR suffix or stale published runtime tags.
"""

import argparse
import os
import subprocess

import common


def delete_versions(jq_filter, label):
    gh = common.require_cmd("gh")
    package_ref = common.manifest_lookup("ghcr.package")
    org, package = package_ref.removeprefix("ghcr.io/").split("/", 1)
    versions = f"/orgs/{org}/packages/container/{package}/versions"

    print(f"Looking for {package_ref}:{label}")
    listed = subprocess.run(
        [gh, "api", "--paginate", versions, "--jq", jq_filter],
        capture_output=True,
        text=True,
        check=True,
    )
    version_ids = listed.stdout.split()
    if not version_ids:
        print(f"No package version found for {label}; nothing to delete")
        return

    for version_id in version_ids:
        subprocess.run([gh, "api", "-X", "DELETE", f"{versions}/{version_id}"], check=True)
        print(f"Deleted {package_ref}:{label} (version id={version_id})")


def delete_pr(pr):
    suffix = common.pr_tag_suffix(pr)
    jq_filter = (
        f'.[] | select(.metadata.container.tags | length > 0 '
        f'and all(endswith("{suffix}"))) | .id'
    )
    delete_versions(jq_filter, f"*{suffix}")


def delete_stale_runtime():
    commit7 = common.manifest_lookup("renode.commit")[:7]
    prefix = f"{common.COMMON_VERSION}-runtime-"
    pinned = f"{prefix}{commit7}-"
    jq_filter = (
        f'.[] | select(.metadata.container.tags | length > 0 '
        f'and all(startswith("{prefix}") and (contains("-pr-") | not) '
        f'and (startswith("{pinned}") | not))) | .id'
    )
    delete_versions(jq_filter, f"stale runtime (not {commit7})")


def parse_args():
    parser = argparse.ArgumentParser(
        description="Delete GHCR bundle versions by PR suffix or stale published runtime tags.",
    )
    parser.add_argument(
        "--stale-runtime",
        action="store_true",
        help="delete published runtime bundles whose Renode commit does not match sim-manifest.json",
    )
    parser.add_argument(
        "--pr",
        help="pull request number whose -pr-N tags should be deleted (default: GITHUB_PR_NUMBER)",
    )
    return parser.parse_args()


def main():
    args = parse_args()
    if args.stale_runtime:
        delete_stale_runtime()
        return

    pr = args.pr or os.environ.get("GITHUB_PR_NUMBER")
    if not pr:
        common.die("PR number required: pass --pr or set GITHUB_PR_NUMBER")

    delete_pr(pr)


if __name__ == "__main__":
    main()
