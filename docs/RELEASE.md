# Before the first public release

What `python3 ~/fm1-base/tools/build.py app --no-ble --release X.Y` and a responsible distribution still need. Checked
on fm1-base c191340: a release build today stops with "a release needs author, install, repo" and writes nothing.

## Build blockers (the release build refuses without them)

1. **`author`** in `app/fm1.toml`: the maintainer's name as it should appear (also the copyright holder named in
   `NOTICE` and `CREDITS.md`).
2. **`repo`**: the public URL of the `lesaefm1` repository.
3. **`install`**: the page that installs the firmware (for example a published copy of fm1-base's web installer).

Already met: `licence`, `tagline`, `description`, `tags`, and a screenshot that passes the build's checks
(`docs/img/lesaefm1.png`, the simulator's own screen).

## Legal and distribution items to settle

- **Copyright holder** of the project's own code: to be named (`NOTICE`, `CREDITS.md`, `fm1.toml` author).
- **JieLi AC79 SDK files in the package** (`uboot.boot`, `cfg_tool.bin`, `cfg/eq_cfg_hw.bin`): fm1-base documents
  them as Apache-2.0, but the SDK checkout here has no licence file. Confirm the licence at the SDK's source, then
  ship `LICENSES/Apache-2.0.txt` with the package.
- **JieLi toolchain**: its files state no licence. It is only a build tool (nothing of it is linked into a USB-only
  build), but its terms of use should be checked; fm1-base's open toolchain (pi32v2-llvm) is an alternative to try.
- **Names**: "FM1" is part of the product name LESAEFM1 and is M-VAVE's model name; "LESAE" is an anagram of
  "EASEL". Both are a matter for a trademark check before the name is published widely (NOTICE states the
  non-affiliation).
- **`voltage_art_refs/`**: the project's own concept drawings still carry the former name "EASEL" in the images;
  regenerate or remove them before the repository is public.
- Internal identifiers (`easel_*`, `ES_*`, `EASEL_*`, file names, the settings magic "EAS1", the state "EPST") keep
  the former name on purpose: renaming them would change no behaviour and would break the stored data's
  compatibility or the history. The test data keeps a user preset named "BUCHLA DNA" on purpose (it checks that a
  user's own names are never changed).

## Ship with every package

`LICENSE`, `NOTICE`, `THIRD_PARTY.md`, `CREDITS.md`, `LICENSES/` (Apache-2.0, OFL-1.1),
`fonts/tex-gyre-heros/GUST-FONT-LICENSE.txt`, `fonts/NOTICE.md`, and the source pointer of `docs/SOURCE.md`.

## Configuration

- Build with `--no-ble`: the first releases are USB-only, and `THIRD_PARTY.md` describes that build only. `fm1.toml`
  keeps `ble = true` for development; a Bluetooth build links JieLi's binary libraries and needs its own review.
- `id_prefix` (`FM-1_7731`) is the package's identity: keep it. A release's identity becomes `FM-1_7731` + XXYYZZ.
- Hardware: the CPU-time and audio-interrupt margins have been measured in the simulator only; a release should be
  played on several units first (fm1-base's advice).
