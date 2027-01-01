# The source of a LESAEFM1 firmware

Every LESAEFM1 firmware package (`.fwsc`) is built from source available to its recipients. The repository is private during the beta. Whoever distributes a package must make this
source available with it, as the MPL-2.0 (section 3.2) and the GUST Font License (LPPL section 7, for the "LESAE
Sans" tables) require.

A package corresponds to exactly three trees:

| Tree | Where | Version |
| --- | --- | --- |
| LESAEFM1 | <https://github.com/davidrdgma/lesaefm1> | the commit or tag named in the release notes |
| fm1-base | <https://github.com/charlesvestal/fm1-base> | `c191340ae6b302e0eb8bd5645d76b09b946ba83e` |
| felucca-bsp | <https://github.com/hugelton/felucca-bsp> (fm1-base's `bsp/` submodule) | `34a15b91507691be3cec026fb39f41b902e8379a` |

The three JieLi AC79 SDK files a package contains (`uboot.boot`, `cfg_tool.bin`, `cfg/eq_cfg_hw.bin`) come from the
SDK version fm1-base's build pins by SHA-256 (`tools/build.py`, AC79NN_SDK_V1.2.1_2023-12-13); fm1-base's
`tools/setup_toolchain.sh` fetches it.

## Rebuilding a package

    git clone --recursive https://github.com/charlesvestal/fm1-base ~/fm1-base
    git -C ~/fm1-base checkout c191340 && git -C ~/fm1-base submodule update
    sh ~/fm1-base/tools/setup_toolchain.sh          # the JieLi toolchain and the SDK files, checked against its lock
    cd lesaefm1
    python3 ~/fm1-base/tools/build.py app --no-ble  # -> app/build/lesaefm1-usb.fwsc (USB only)

Public beta v0.1 uses the USB-only build without --release to preserve the stable identity FM-1_773100. The version is recorded by the GitHub release tag.

A release should ship, beside the package: `LICENSE`, `NOTICE`, `THIRD_PARTY.md`, `LICENSES/`,
`fonts/tex-gyre-heros/GUST-FONT-LICENSE.txt` and `fonts/NOTICE.md`, and a pointer to this source.
