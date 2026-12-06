# PC game symbols

The ASI looks up original game functions and globals by name in [`src/regions.inc`](../src/regions.inc). That file records the decompilation commit, the US image base, the supported executables and one row per symbol with its relative virtual address (RVA) in each executable. Ordinary builds use the checked-in file.

## Check or refresh names

From the ASI repository root, use Python 3.10+ and Git. The only external input is a clone of [woodys-workshop/toy2-pc-decomp](https://github.com/woodys-workshop/toy2-pc-decomp):

```sh
decomp=/path/to/toy2-pc-decomp
git clone https://github.com/woodys-workshop/toy2-pc-decomp.git "$decomp"
python3 tools/symbol_names.py --decomp "$decomp"
```

[`symbol_names.py`](../tools/symbol_names.py) reads Git blobs from the full commit ID in `regions.inc`. The clone may be bare, dirty, or checked out at another commit. The tool matches each US RVA to the qualified declaration at its `GLOBAL`, `FUNCTION`, `STUB` or `LIBRARY` marker, including CRT comment names such as `_fopen`. The decomp's `tools/Resources/functions_map.txt` is a progress list: it omits globals and some functions, and some spellings differ from the declarations.

To evaluate another revision, fetch it into the clone and pass its **full commit ID**. Both it and the recorded commit must be present. A check exits nonzero if the pin or names differ. `--patch` prints the proposed changes to stdout and the rename list to stderr. It does not edit either checkout.

```sh
target=$(git -C "$decomp" rev-parse 'origin/main^{commit}')  # or a specific reviewed commit
patch_file=$(mktemp)
python3 tools/symbol_names.py --decomp "$decomp" --commit "$target" --patch > "$patch_file"
```

An empty patch means the names and the recorded commit already match. Otherwise, inspect the patch and check it against the ASI working tree before applying it:

```sh
git apply --stat "$patch_file"
git apply --check "$patch_file"
cat "$patch_file"
git apply "$patch_file"
python3 tools/symbol_names.py --decomp "$decomp" --commit "$target"
```

A rename requires unique markers of the same kind at the same original US address in both commits (`STUB` and `FUNCTION` are compatible). The patch updates game lookups and qualified symbol literals in the ASI, C++ tests and regional checks.

The generated symbol rows stay sorted by name, each with its RVAs in region order. Missing markers, reused names, code/data changes or a stale US column need investigation. To add a symbol, use the regional generator below to establish its addresses. A name-only check cannot establish an address for a new region, a field offset, or a changed calling convention.

## Regenerate regional addresses

To regenerate or verify the addresses, run [`generate_regions.py`](../tools/generate_regions.py) with [uv](https://docs.astral.sh/uv/). It uses Python 3.11+ and declares its dependencies in the script. In addition to the decompilation clone, supply two directories:

- `--regions`: the 14 unmodified `toy2.exe` files from the supported discs and a `manifest.json`. Its `images` array has one object per region with `region`, `exe` (path relative to this directory), `exe_sha256`, `iso` and `member` (the original disc and member names for the report). Region labels are `czech`, `danish`, `dutch`, `finnish`, `french`, `german`, `italian`, `norwegian`, `polish`, `russian`, `spanish`, `swedish`, `uk` and `us`.
- `--symbols`: one `<region>.json` per executable. Each has `build.label` (region), `build.sha256`, `build.image_base` (hex string) and `source.decomp_commit` (full Git commit ID). `us.json` maps names under `symbols` to their `kind` and hexadecimal `address`. Each other file has a sorted `blocks` array: `first` and `last` are the endpoints of a verified range of US symbols and `address` is the corresponding regional address of `first`. All three addresses are hexadecimal strings. The symbol data and original executables are not distributed with the client.

```sh
regions=/path/to/originals-and-manifest
symbols=/path/to/regional-symbols
uv run tools/generate_regions.py --decomp "$decomp" --regions "$regions" --symbols "$symbols" --check
uv run tests/soul_regions.py --decomp "$decomp" --regions "$regions" --symbols "$symbols"
```

Use `--output /path/to/new/regions.inc` instead of `--check` to generate a new file, then diff it against `src/regions.inc`. `--report /path/to/new/report.json` records executable hashes, ISO members, RVAs and operand-derived addresses. Both output options require unused file names.

The regional tables must all record the same decompilation commit. That commit can differ from the one pinned in `src/regions.inc`, which supplies the names. The generator uses a block only for symbols present in the supplied US table at the verified address and with the same symbol kind (`stub` and `function` are compatible). A new marker inside a block is insufficient evidence for a regional address.

Each executable must match both SHA-256 inputs. The generator checks the mapped code/data section and counts signature matches across `.text`. The report's `operands` gives the AP check for each recovered global; `operand_only` lists addresses absent from that region's port. For example, the French joystick state comes from the original `GetDeviceState` destination and button mapping. Its **name** still comes from the US decomp. The [Souls/Rex checks](../tests/soul_regions.py) verify call sites and level-specific uses. These are static checks.

Native instruction/field offsets and Archipelago item and location names have separate sources. For example, `tools/generate_coin_map.py` joins APWorld coin identities to PC data, and `tools/convert-rex.py` reads the APWorld's Rex placements. A decomp name refresh does not regenerate those inputs.
