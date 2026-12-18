# Run Matter in Renode

Use Renode to commission and control a simulated Matter-over-Thread device.
The simulation includes a Linux Matter hub with OTBR, BlueZ, and `chip-tool`,
plus separate Thread and Bluetooth LE radio co-processors (RCPs). The harness
loads the Matter hub and RCPs from a checkpoint and connects with your simulated Matter SoC.

## Quickstart

Install Python 3.11+, the .NET 8 SDK, and ORAS (`brew install oras` on macOS).
Published runtimes are available for Linux x86-64 (including WSL2 on x86-64)
and Apple Silicon macOS. If you need a different or modified runtime, see
[Build a local Renode runtime](#build-a-local-renode-runtime).

Bring a Matter SoC application ELF from a local build or a **Build Dev apps**
artifact. Use an ELF built for the board you pass to `--board`. The examples
below use a Matter-over-Thread lighting app built for `brd4187c`. MG24, MG26, and SixG301
boards have been exercised in this simulation.

From the repository root, fetch the published artifacts and install the
harness dependencies:

```sh
python3 renode_integration/scripts/fetch_bundle.py
python3 -m pip install -r renode_integration/harness/requirements.txt
python3 -m pip install --no-deps -e renode_integration/out/bundle/test_lib
```

The harness uses the artifacts in `renode_integration/out/bundle`. If GHCR
requires authentication, follow the [troubleshooting steps](#troubleshooting)
before fetching. To try artifacts from a pull request, add `-p PR-NUM` to
`fetch_bundle.py`. It prefers the PR tag for each bundle and falls back to
the published base tag when that PR tag is unavailable.

Run the lighting demo from the repository root:

```sh
./renode_integration/harness/renode_test.py \
  --app lighting_app \
  --board brd4187c \
  --matter-elf /path/to/matter_thread_soc_lighting_app_freertos.out
```

The harness loads `linux-booted-thread.save`, commissions the device as node
**101**, runs the lighting_app commands from [`demo_flows.yaml`](harness/demo_flows.yaml),
and exits. The log includes Matter hub and Matter SoC UART output
(`[matter_hub]:[CLI]:` and `[matter_soc]:[CLI]:`).

## Control the simulated device

Use `--interactive` to commission the device and keep the simulation running
at a `hub>` prompt:

```sh
./renode_integration/harness/renode_test.py \
  --board brd4187c \
  --matter-elf /path/to/matter_thread_soc_lighting_app_freertos.out \
  --interactive
```

Run hub shell commands such as:

```text
hub> chip-tool onoff on 101 1
hub> chip-tool onoff read on-off 101 1
hub> chip-tool onoff off 101 1
hub> exit
```

The prompt accepts commands that run to completion without additional input.
A failed command is reported and returns you to the prompt. Use `exit`, `quit`,
Ctrl-D, or Ctrl-C to stop the harness. Hub commands affect the running simulation
until you stop, that state is not saved. Each new run starts a fresh simulation
and commissions the device again.

During an interactive or manual provisioning session, connect to the Matter hub with
`nc localhost 4540` or the Matter SoC with `nc localhost 3452`.

Use `--app` with `--interactive` to select an app-specific setup. For the light
switch, supply the switch ELF and its companion lighting ELF, both built for
the selected board:

```sh
./renode_integration/harness/renode_test.py \
  --app light_switch_app \
  --board brd4187c \
  --matter-elf /path/to/matter_thread_soc_light_switch_app_freertos.out \
  --extra-elf /path/to/matter_thread_soc_lighting_app_freertos.out \
  --interactive
```

The switch is NodeID **101** and the light is NodeID **102**. Omit `--interactive`
to run that app's predefined demo flow and exit.

## Run sanity tests locally

The following example uses `brd4187c` lighting app to commission the device and run the full suite.
The optional `--save` keeps the commissioned checkpoint for later runs.

```sh
./renode_integration/harness/renode_test.py \
  --sanity-test \
  --board brd4187c \
  --matter-elf /path/to/matter_thread_soc_lighting_app_freertos.out \
  --save renode_integration/out/commissioned.save
```

To run a selected test with fresh commissioning, pass the test name, ELF, and
board. When you omit `--checkpoint`, the harness commissions the device
automatically before running the selected tests.

```sh
./renode_integration/harness/renode_test.py \
  --sanity-test test_tc_i_2_02 \
  --board brd4187c \
  --matter-elf /path/to/matter_thread_soc_lighting_app_freertos.out
```

To reuse the commissioned checkpoint, pass it with the selected test names:

```sh
./renode_integration/harness/renode_test.py \
  --sanity-test test_tc_i_2_02 test_tc_cnet_4_22 \
  --checkpoint renode_integration/out/commissioned.save
```

With no test names, `--sanity-test` runs the full suite. Each post-commission
test starts from the already commissioned checkpoint. A multi-test run reports each
result, continues past failures, and exits nonzero if any test fails. To
commission and save the checkpoint alone, use `--sanity-commission --save PATH`
with the matching ELF and board.

## Test provisioning manually

Complete the quickstart setup and fetch the provisioning image with
`--require-provision` so a missing image fails immediately:

```sh
python3 renode_integration/scripts/fetch_bundle.py --require-provision
```

Use a Matter build containing `matter_provision_channel`. Put Simplicity
Commander (`commander`) on your `PATH` and initialize the Simplicity SDK
submodule if needed (`git submodule update --init third_party/simplicity_sdk`).
The NVM3 helper uses the SDK board metadata to resolve the target part and
the linker map to locate NVM3. Use the linker map from the same build as the
ELF and pass the same board to both commands.

```sh
python3 renode_integration/scripts/make_provision_nvm3.py \
  --map /path/to/matter_app.map \
  --board brd4187c \
  --output renode_integration/out/nvm3-provision.hex

./renode_integration/harness/renode_test.py --provision \
  --matter-elf /path/to/matter_app.out \
  --board brd4187c \
  --nvm3-hex renode_integration/out/nvm3-provision.hex
```

The NVM3 image sets key `0x87228=1` to request provisioning. The harness
attaches and mounts the provisioning disk and opens a hub prompt with an
uncommissioned SoC. Run this workflow in an interactive terminal. Use
`--provision-image PATH` to supply a different provisioning disk.
`--provision` requires `--nvm3-hex` and is incompatible with `--app`,
`--extra-elf`, and `--interactive`.

Wait for provisioning readiness in the streamed SoC UART log, then use the
reported BLE address to read back a value from the `hub>` prompt:

```text
hub> provision read vendor_id -c bt:BLE-ADDRESS -o /tmp/provision-read.json
hub> cat /tmp/provision-read.json
hub> exit
```

## Troubleshooting

| Problem | What to do |
|---------|------------|
| GHCR pull fails with an authentication error | Check that your account has access to the package. Run `oras login ghcr.io`, enter your GitHub username and a [personal access token (classic) with `read:packages`](https://docs.github.com/en/packages/working-with-a-github-packages-registry/working-with-the-container-registry#authenticating-with-a-personal-access-token-classic), then retry the fetch. |
| Fetch warns that the host runtime is missing | Fetch downloads the common bundle even without a host runtime. Use a published runtime, [build one locally](#build-a-local-renode-runtime), or have a maintainer dispatch the runtime workflow for a published host. |
| Checkpoint fails to load | Use the runtime that created it. If you built Renode locally or changed the common artifacts, regenerate the checkpoint. |
| `matter-services` times out | Check `/tmp/*.log` on the hub console. |
| `provision: matter-provision disk is not mounted` | Launch with `--provision` so the harness attaches and mounts the disk. Verify checkpoint compatibility. |
| A new Thread network is needed | Run `matter-thread-init --force` on the hub console during a running session. |

## Build a local Renode runtime

To test against a different Renode build, fetch the common artifacts first.
Build from the pinned commit by omitting `--src`, or point `--src` at a local
Renode checkout containing `tests/test_lib`. Assemble the runtime, install its
test library, and regenerate the checkpoint. Run from the repository root:

```sh
python3 renode_integration/scripts/fetch_bundle.py
python3 renode_integration/scripts/build_renode.py --src ~/src/renode
python3 renode_integration/scripts/assemble_bundle.py
python3 -m pip install -r renode_integration/harness/requirements.txt
python3 -m pip install --no-deps -e renode_integration/out/bundle/test_lib
python3 renode_integration/harness/generate_checkpoint.py
```

## Artifacts and CI

### Directory layout

| Path | Purpose |
|------|---------|
| `sim-manifest.json` | Pinned inputs and GHCR package configuration |
| `guest/dts/` and `guest/rootfs-overlay/` | ZynqMP device tree and Matter guest files |
| `scripts/` | Build, assembly, fetch, and publishing tools |
| `harness/` | pyrenode3 harness, demo and sanity flows, and checkpoint generation |
| `out/bundle/` | Fetched or locally assembled artifacts (gitignored) |

### Published bundles

ORAS artifacts are stored at `ghcr.io/siliconlabssoftware/matter-renode-sim`.
The tags use the `COMMON_VERSION` value `vN`. Runtime tags also include the
first seven characters of `renode.commit`. Each host runtime is built
independently from the same common inputs, and its checkpoint is tied to
the Renode build that created it.

| Tag | Contents |
|-----|----------|
| `vN-common` | `matter-rootfs.ext2`, `matter-tools.ext2`, DTB, and RCP ELFs |
| `vN-runtime-<renode>-linux-x64` | Portable Renode, `test_lib`, and checkpoint for CI, Linux, and WSL2 |
| `vN-runtime-<renode>-osx-arm64` | Portable Renode, `test_lib`, and checkpoint for Apple Silicon macOS |
| `vN-provision` | `matter-provision.ext2` with the provisioning tool and its Python runtime and dependencies |
| `<tag>-pr-<PR-NUM>` | PR-specific build of any of the above |

### Artifact workflows and updates

- [Renode Matter Hub](../.github/workflows/renode-matter-hub.yaml) builds the
  RCPs, rootfs and DTB, and tools image, then assembles the common bundle and
  passes it to the runtime workflow. It runs for guest or rootfs build
  script changes on PRs targeting and pushes to `main` and `release_*`.
  Dispatch this workflow for RCP or chip-tool updates. The tools image build
  uses the `ubuntu-24.04-arm` runner.
- [Renode Runtime](../.github/workflows/renode-runtime.yaml) builds the host
  runtime matrix. When called without a common bundle artifact, it fetches
  common artifacts from GHCR. It also runs for manifest or Renode build
  script changes on PRs targeting and pushes to `main` and `release_*`.
- [Renode Provisioning Artifacts](../.github/workflows/renode-provisioning-artifacts.yaml)
  builds the provisioning image for `matter_support`, submodule configuration,
  or provisioning build script changes on those branches.
- [Renode Artifacts Cleanup](../.github/workflows/renode-artifacts-cleanup.yaml)
  removes PR tags when a PR closes. After a base runtime publish, the runtime
  workflow calls it to remove stale runtime tags.

Bump `COMMON_VERSION` in [`scripts/common.py`](scripts/common.py) for changes
to the common bundle, such as guest or RCP updates. For a Renode-only update,
change `renode.commit` in [`sim-manifest.json`](sim-manifest.json) to trigger a
runtime rebuild. Regenerate the checkpoint after any change to Renode,
the hub topology, rootfs, tools image, DTB, or RCPs.

Publishing uses `ACTIVE_BRANCHES` in `scripts/common.py`. A PR targeting an
active branch publishes PR tags. A qualifying push or a manual dispatch with
`publish=true` on an active branch publishes base tags. If a PR's tests
started before its bundles were published, rerun them after publishing
finishes.

### CI tests

- [Renode Demo Tests](../.github/workflows/renode-demo-tests.yaml) runs after
  a successful **Build Dev apps** or **Packages Validation** run on `main`
  or `release_*`. It downloads the `renode-demo-full-<app>-<platform>`
  artifacts from the triggering run and selects ELFs by board. Each parallel
  job runs one app and board from [`renode_config.py`](harness/renode_config.py),
  loads that board's Renode platform definition, and streams hub and SoC UART
  logs through `test_lib` in the job console. Renode's own logger
  is written to `renode_integration/out/logs/`. Failed jobs keep that file,
  print a one-line pointer to the `renode-log-*` artifact, and upload the log
  directory. Successful jobs delete the file. Define
  per-app commands in [`demo_flows.yaml`](harness/demo_flows.yaml).
- [Renode Sanity Tests](../.github/workflows/renode-sanity-tests.yaml) runs
  from the source and package-based **Build Dev apps** workflows after the
  lighting app builds. It mirrors the Jenkins sanity suite for `brd4187c`
  using [`sanity_flows.yaml`](harness/sanity_flows.yaml). The commission job
  runs `--sanity-commission` (including `test_tc_commission`), uploads
  `commissioned.save`, and emits the test matrix. Each later job restores
  that checkpoint for one test. The matrix is skipped if commissioning
  produces no checkpoint. Pilot jobs use `continue-on-error: true`.

### Build details

- The rootfs build verifies the Antmicro ZynqMP base image against its pinned
  SHA-256 and applies the guest overlay with `debugfs`.
- The tools image build uses the pinned OTBR source and CMake settings, Ubuntu's
  BlueZ and D-Bus packages, and shared libraries resolved with `ldd`.
  `S99matter-services` runs the tools through the bundled loader in the
  Buildroot guest and installs the D-Bus configuration at boot.
- The provisioning image bundles the `matter_support/provision` tool, pinned
  Python wheels, and an arm64 Python runtime in the same ext2 image.
- [`generate_checkpoint.py`](harness/generate_checkpoint.py) boots the hub and
  RCPs through `MatterSim`, waits for `matter-services: READY`, logs in, forms
  the Thread network, and saves `linux-booted-thread.save`. The macOS runtime
  smoke test loads that checkpoint with the same harness.
