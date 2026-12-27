# Board profiles and asset store

Open **Tools → Handset library** or press **Ctrl+L**. Select a handset for
its identity records, backups and write history. Browse the firmware and
EEPROM libraries for reusable images. Importing copies the bytes into a
local store and leaves the source directory or file unchanged.

Use `--store DIR` or `DCT3_STORE` to choose the store. The default is a
`dct3-store/` directory in the current workspace.

```sh
dct3 store init --store dct3-store
dct3 store info --store dct3-store
```

The store layout is versioned JSON metadata plus SHA-256-addressed blobs:

```text
dct3-store/
  store.json
  boards/<COBBA>/profile.json
  boards/<COBBA>/identity/revisions.json
  boards/<COBBA>/snapshots/*.json
  boards/<COBBA>/history/*.json
  recovery/<unbound-id>/recovery.json
  library/firmware/<recipe-id>/recipe.json
  library/eeprom/<recipe-id>/recipe.json
  library/backup/<recipe-id>/recipe.json   (legacy imports)
  inbox/
  blobs/sha256/ab/<sha256>
```

## Board profiles and recovery records

A board profile is keyed by uppercase COBBA once it is known. If COBBA is
not available, an import creates an unbound recovery record instead. Hardware
facts (model, product, chip, ASIC) come from the imported data; identity
fields are stored as revisions with per-field provenance.

```sh
dct3 board import --store dct3-store --base backup/8210-original \
  --cobba 00821042 --imei IMEI_8210 --original-imei IMEI_8210 \
  --source service-read --label bench-8210
dct3 board import --store dct3-store --eeprom backup/5110-ee \
  --model 5110 --cobba 00511042 --source eeprom-read
dct3 board list --store dct3-store
dct3 board show 00821042 --store dct3-store
```

Import without `--cobba` creates an unbound recovery record:

```sh
dct3 board import --store dct3-store --base backup/unreadable-phone \
  --imei IMEI_ASSERTED
```

When COBBA is later read, bind that record to the canonical board profile:

```sh
dct3 board bind unbound-YYYYMMDD-HHMMSSZ-0000 --cobba 00511042 \
  --store dct3-store
```

Single NOR or EEPROM images can be imported with `--model` and a positional
file; single reads are recorded with `single-read` trust, never as verified
pairs. External EEPROM images decode IMEI, original IMEI and security code
from the model record map and record them with `eeprom-image` provenance when
the user did not supply those fields.

Add or update identity evidence from a live service read or manual record:

```sh
dct3 board identity 00821042 --imei IMEI_8210 --original-imei IMEI_8210 \
  --msid MSID_13_BYTES --flash-crc HEX --seccode 12345 --serial DEVICE123 \
  --source mbus-service --store dct3-store
```

`--source` records where the values came from, for example `flash-path`,
`mbus-service`, `fbus-service`, `eeprom-image` or `user-asserted`.

A live service read can be recorded directly:

```sh
dct3 service --model 8210 --port /dev/ttyUSB0 --power button --read \
  --store dct3-store --label bench-8210
```

A valid IMEI and COBBA create a revision under that handset. With a valid
IMEI and no COBBA, the read goes to **Recovery**. Supply `--cobba HEX` to
require a match before saving anything. A missing, placeholder or invalid
IMEI stays in the read report and does not create an identity revision.
Check the handset label if cross-flashed firmware reports unexpected values.

## Portable profile bundles

Export one board or recovery record, including its referenced raw blobs, to
a standard stored-ZIP `.dct3profile` archive:

```sh
dct3 board export 00821042 -o 8210-00821042.dct3profile --store dct3-store
dct3 board export unbound-YYYYMMDD-HHMMSSZ-0000 \
  -o recovery.dct3profile --store dct3-store
dct3 board import-bundle 8210-00821042.dct3profile --store other-store
```

The bundle has a `manifest.json` with blob hashes plus
`boards/<COBBA>/...` or `recovery/<id>/...` metadata and
`blobs/sha256/...` files. Import verifies every blob hash, adds only new
snapshots/history, merges new identity revisions by ID, and refuses
conflicting entries instead of overwriting existing data. Re-importing the
same bundle is idempotent.

**Import bundle** (or `board import-bundle PATH`) also accepts a component
folder tree. It walks nested folders and classifies each component:
embedded or nested `.dct3profile` archives, combined or split FIASCO releases
(`.fiasco`, `.pkg`, `0B` records), KNK files, flat NOR images (`.fls`/`.bin`),
external EEPROM images and `pair.txt` EEPROM backups, compact or partition
in-flash NVRAM/EEPROM blobs, and Wintesla service files. Detected firmware,
FIASCO, external EEPROM and NVRAM components are stored in the firmware or
EEPROM library as recipes with model/layout metadata; profile archives import
their boards or recovery records. Pair directories are imported once, model
hints come from the selected `--model` or folder/file names, and unrelated
files are reported as skipped instead of aborting the walk. In the desktop the
walk runs in the background with a progress message and done/total counter in
the status bar, streams imported component lines to the log, and refreshes the
profile tree when it finishes. Model hints from the folder path and the
firmware's own product tags take precedence over a stale selected-model hint.
The firmware and EEPROM library trees are grouped by model, then product code
(for example `8210 -> NSM-3 -> recipes`). Opening the tree or running
`dct3 library repair-models --store DIR` reclassifies old recipes whose stored
model disagrees with the model in their path or firmware tags, and moves
unresolved generic images to Unclassified.

## Firmware and EEPROM library

```sh
dct3 library import --store dct3-store --model 8210 --name '8210 custom' \
  --tag tested backup/release.fls
dct3 library import --store dct3-store --kind eeprom --model 5110 \
  backup/5110-virgin.bin
dct3 library list --store dct3-store --model 8210
dct3 library show RECIPE_ID --store dct3-store
```

Imports detect FIASCO, KNK, flat NOR and external EEPROM inputs, store source
blobs once by SHA-256, and decode available metadata such as checksum state,
NokiX signatures, block/security metadata or KNK start/type. Importing the
same source under the same name reuses the existing recipe.

Select a model in the desktop library to see the board profile. The memory
map shows PPM examples, the protected settings area, ROM identity format and
known EEPROM fields. External EEPROM addresses are byte offsets. Internal
offsets refer to the logical Store A data, whose physical location can change.
The flash list separates chips observed on the bench from other catalogue
parts with the same capacity. A handset's **Hardware** page keeps information
saved from that unit separate from these model defaults.

Select a FIASCO release for the component list. The desktop reads the checked
0B records and lists MCU, PPM with the pack code, and recognised EEPROM or PMM
blocks alongside their source filenames. One combined file can supply several
packs. Older recipes without this index are inspected when selected. This
leaves their stored files and metadata unchanged.

![A sample FIASCO release showing MCU, five named PPM packs and PMM](images/library-components.png)

## Recovery intake and untrusted evidence

**Add handset** in the tree (or `board import`) accepts a backup folder,
`pair.txt` or readable image. To start with the connected phone, select the
physical model and power setup. In **Add handset**, choose **Identify**.
Leave the backup field blank to save just the handset and its identity.

**Battery + relay** and **Dual relay** read the COBBA through the flash
loader, close that session and start the installed firmware for MBUS or
FBUS identity. A permanently fitted battery may keep the phone on, so the
tool can request MBUS shutdown before the loader starts. Dual relay cuts
both supplies between starts. **Relay only** and **Battery + button** keep
Identify to the loader read. Service on battery needs a normal startup.
Check the reported identity against the label before saving.

The desktop also creates a handset from the first successful backup when
COBBA is available. The original files stay in `dct3-output`. The verified
pair appears under **Handsets → [handset] → Backups and snapshots** and
a NOR pair can be used as the Base. On the CLI, add `--store DIR` to
`backup` or `eeprom backup` to keep that evidence in a store. Add
`--cobba HEX` to require the selected handset.


With no COBBA the import creates an unbound recovery record. Single readable
NOR/EEPROM images are stored as `untrusted-before` evidence rather than
verified pairs. **Bind recovery** merges the record into the canonical COBBA
board profile.

## Compose a recipe with board identity

```sh
dct3 board compose 00821042 --recipe RECIPE_ID -o composed.fls \
  --store dct3-store
```

Composition uses the board COBBA and the most recent usable values from that
board's identity revisions. A flat NOR recipe is provisioned with the board IMEI,
original IMEI, security code and serial; NokiX `kill_faid_check` recipes use
the `DEADFA1D` seed. External EEPROM recipes use the recipe/`--flash-crc`
seed or the model default and validate checksums. Computed targets are saved
as `composed-target` snapshots and history events.

### Reviewing an identity before writing

Cross-flashing is allowed. Choose the physical handset and its fitted flash
capacity. With a handset selected, the desktop checks a full FLS or an
assembled FIASCO target when you select a scope that replaces EEPROM. It
repeats the check before writing. The default **MCU + PPM** scope preserves
settings. A safe write that leaves EEPROM unchanged also needs no identity
choice. A full Fast write replaces every sector.

The check uses the current valid handset identity, including original IMEI
and serial when available. It checks the active FAID against the handset's
COBBA and the selected firmware's flash CRC. A previous release can have a
different CRC. For **EEPROM only**, the program in Base supplies the CRC.
A valid match proceeds directly to normal review.

If there is a mismatch, choose how to prepare the image.

- **Provision from library** applies this handset's saved identity to a
  new copy. The source file and library recipe stay unchanged.
- **Update FAID in a copy** appears when the identifiers already match.
  This updates FAID and the affected checksums, preserving the other settings.
- **Use saved EEPROM** can restore the entire settings partition, including
  calibration, when the image has no identity frame. It requires a verified
  library Base for this handset with matching identity and an identifiable
  firmware seed.
- **Use image as-is** keeps the mismatch. The phone may fail to start.
  This choice applies to the reviewed target and handset only. Changing
  the image or cancelling the write requires another decision.

Selecting an image never starts a write. Check the scope, the final digest
and any checksum warnings before confirming **Overwrite EEPROM**.

![Identity review in the Windows build with synthetic handset data](images/identity-review.png)

The CLI checks `plan`, `simulate`, `write` and `emu-flash` with
`--store DIR --cobba HEX`. Use `--imei` for an explicit IMEI expectation.
`--allow-identity-change` accepts a mismatch for one command. A write still
requires `--overwrite-eeprom` and the exact `--confirm` digest. To prepare
a new copy with the stored identity, use `board compose`. External EEPROM
`provision`, `restore` and `refresh` also support the handset check and
one-command override.

Recovery writes use `--recovery` (implies `--fast` and full verification):

```sh
dct3 write --model 8210 --recovery --scope full --overwrite-eeprom \
  --confirm TARGET_SHA256 -o readback.fls composed.fls
```

The journal records `mode recovery`. A recovery target is validated by full
readback just like a normal write.

## Active handset and board-first Base

The main window shows the active handset and backup status at the right of
the toolbar. Click the panel to select a different handset, add one or clear
the active selection. A store with one board selects it on startup if it
matches the requested model. The selected handset is the target for recipe
composition, write review and automatic backup storage.

Find NOR and external EEPROM captures in **Handsets → [handset] → Backups
and snapshots**. **Backup twice** stores the matching NOR pair once and
selects it as **Base** using `board://<COBBA>/<snapshot-id>`. Single reads
are useful for inspection. They and external EEPROM captures do not qualify
as NOR Base images. After a verified write, the new verified readback becomes
the active Base. Preparing an older snapshot without a recorded write scope
defaults to MCU + PPM.

On supported layouts, the [settings check](native.md#ui-settings-reset-and-storage-readback)
can flag an interrupted save even when both reads agree. The Library
keeps this backup with the handset and labels it **Check settings** in
the Base picker. It skips automatic selection, identity import from the
image and the offer to copy its EEPROM into a target. You can still
select the copy for recovery. Earlier records without a settings check
keep their existing behaviour.

**Recovery records** holds captures awaiting a handset. Use **Handset → Bind
to board** on an unbound record to associate it with a verified COBBA. A
matching legacy backup recipe stays on disk and is hidden when its model and
source digest match an existing snapshot. An unmatched legacy file is shown
under Recovery. The desktop never guesses a handset from a donor IMEI.

The **Flash** menu shows the compressed read and write settings. The store
remembers both in `preferences.json`. Compressed reads default on for
BusC-capable physical models. On a raw RS01 `FAIL rs_send` during Backup,
Read or Verify, the desktop attempts to power down the phone and retry once
with compressed reads. The desktop never restarts an entire write this way.
When the station reports a COBBA during bootstrap, the host checks it against
the selected board before continuing.

**Flash → Provision image...** prefills identity fields from the active
handset and its Base chooser can select a full-image firmware recipe from
the library (`recipe://<id>`), the active board backup, or a file. The
built image opens the normal write review, and a recipe-based provision
keeps its library recipe ID in the recorded write history.

After a successful verified write with an active physical handset, the
desktop offers a post-boot service check over the selected MBUS or FBUS
connection. The result updates the board status.

## Identity from the library and in-flash EEPROM writes

**Provision image...**, **Service / identity...**, the board identity revision
dialog and the in-flash EEPROM dialog have **Identity from library...**
pickers. They collect identity records from board identity revisions (latest
valid fields merged across revisions, including the latest service flash CRC),
legacy backup recipes, and firmware/EEPROM recipe donor metadata. Broken
placeholder revisions such as `000000000000000`, `656565656565656` or security
code `00000` are ignored when selecting valid identity fields.

To discard a bad read, expand **Identity** under the affected handset or
recovery record and select the individual revision. Choose **Handset → Delete
identity revision** or press **Del**. Check the owner, revision and identity
values, then choose **Delete revision**. **Cancel** is the default. This
removes the revision locally and refreshes the active identity fields. It
leaves backups, service history and earlier exports intact. These can still
contain the observed values. The store retains the discarded revision ID so
merging an older profile bundle does not silently restore it.

Selecting an in-flash NVRAM/EEPROM recipe from the library tree (for example
an 8290 settings image on a cross-flashed 8210 board) opens a provisioning
dialog with recipe model, target board, IMEI, original IMEI, COBBA, security
code, device serial, flash CRC and output path. **Identity from library...**
fills the fields, **Build EEPROM & review write** bakes the ROM6 identity,
repairs any stale archived settings checksums against the current Base image,
and opens normal EEPROM-scope write review. EEPROM-scope safe writes preserve
the live cross-flashed MCU/PPM program instead of rejecting it when it differs
from the stored Base backup. The CLI `provision` command accepts
`--original-imei IMEI` to match the GUI provisioning fields.

## Recipe metadata and linked flash seeds

```sh
dct3 library annotate RECIPE_ID --layout settings=0x3d0000,ppm=0x340000 \
  --patch kill_faid_check=true \
  --validation emulator_booted=true,registered=true,checksum_clean=true
dct3 library link EEPROM_RECIPE_ID --flash-recipe FIRMWARE_RECIPE_ID
```

Annotations store explicit custom layout, patch and validation metadata.
`library link` (or `board compose --flash-recipe FIRMWARE_ID`) couples an
external EEPROM recipe to the selected flash recipe's seed. Composition reads
the flash recipe's `kill_faid_check`/`DEADFA1D` or PPM-end seed automatically
and reports the automatic seed in its warnings.

## Write history and post-boot checks

Writes and external EEPROM restores record readback snapshots and `write`
events under the selected board profile (`--store DIR --cobba COBBA`). Before
a NOR write, the verified base/backup is also stored as a `pre-write` rollback
snapshot linked from the write event; fast writes without readable backup data
link the backup path and digest instead. External EEPROM restores store the
pre-write pair as a `pre-write` rollback snapshot. The board profile records
the last write mode, target/readback hashes, pre-write/backup link, journal,
recipe and identity revision.

```sh
dct3 board postcheck COBBA --model M --port /dev/ttyUSB0 --power button \
  --bus mbus --store dct3-store
```

The post-boot read must confirm the selected COBBA before it can add a
history event. It compares the current valid IMEI and any recorded original
IMEI, then saves the `post-boot-check` result. A match marks the handset
`verified` (or `restored` after a recorded write). An IMEI mismatch fails
the check and stays in history. The expected flash CRC comes from the
last write's fully verified physical NOR readback when available, otherwise
from the handset record. A difference produces a warning.
The free MSID hash can vary between starts and is ignored.

## Redacted profile bundles

```sh
dct3 board export COBBA -o diagnostic.dct3profile --redacted --store dct3-store
```

A redacted bundle contains metadata, referenced recipe metadata and hashes but
no raw blobs and replaces sensitive identity values with `REDACTED`. It is for
diagnostics only and cannot be imported as a profile. Normal bundles include
referenced recipes and their source blobs so composition works after import
into another store.

## Desktop profile tree

In the desktop **Flash** menu, **Recovery write mode** enables fast writing
with full readback verification. Turning it off restores the previous
settings. [Identity review](#reviewing-an-identity-before-writing) applies
when a write would replace EEPROM.

### Handset library

Open **Library** on the toolbar, **Tools → Handset library** or **Ctrl+L**.
The left pane shows handsets, recovery records and the firmware and EEPROM
libraries. Each handset owns its backups. Browse with the arrow keys. Click an underlined value to
follow its link. Click a plain value and use **Ctrl+C** to copy the complete
value, or **Ctrl+A** then **Ctrl+C** to copy the record. Right-click text for
**Copy**, **Paste** or **Select All**. Paste is enabled for editable fields.
Long values wrap.
The tree and the details pane scroll separately.

Browsing leaves the active handset alone. **Use handset** selects the working
board and fills the identity forms and Base from that board. A newly added
handset with a COBBA becomes active. The buttons below the tree show the
main actions for the current selection. The menu bar keeps the other actions
in a consistent place.

| Menu | Actions |
| --- | --- |
| File | Add handset (**Ctrl+N**), add recipe, import or export a bundle, close |
| Handset | Use handset, read identity, add, compare or delete a revision, run a post-boot check, bind a recovery |
| Snapshot | View, edit a copy, compare, compose from a snapshot, use a verified Base or prepare a write |
| Recipe | Add a recipe, compose for a handset or prepare a write |
| View | Go to hardware, identity, snapshots or history, or refresh the library |

**Handset → Read identity** performs a live MBUS/FBUS service read for the
selected board. If the phone reports a different COBBA, the read stops
before updating the profile.

**Snapshot → View snapshot** opens the decoded fields beside the hex/ASCII
pane. Selecting a field highlights its bytes. Scroll the bytes directly to
inspect neighbouring data. The status area shows the field's value, origin
and any checksum note. Calibration and unknown regions are read-only.
**Compare snapshots** compares two
snapshots on the same board and groups firmware, settings, identity,
calibration, checksum-only and NokiX changes with byte ranges, the identity
delta (IMEI, original IMEI, COBBA, MSID, Flash CRC, security code, SIMlock)
and recipe notes. On mapped in-flash layouts, it also compares the current
value of Store A field `0701` independently of its position in the journal.
Use a known-good image for that handset as the reference when
[checking a UI reset](native.md#ui-settings-reset-and-storage-readback).
**Edit a copy** stages semantic edits (IMEI,
original-IMEI mirror, security code, counter, serial, SIMlock pair slot,
COBBA/MSID/flash CRC), shows a preview diff and checksum validation, and
warns when checksum repair would re-sign source data that was already stale.
**Save as snapshot** writes a new file and a linked `edited-copy` snapshot plus
history event. The source snapshot and recipe blobs are never modified.

**Compose from snapshot** uses the selected snapshot as the source and
records the link in its history. **Snapshot → Prepare write** selects the
owning handset and stages a new file for review. Older NOR snapshots without
a recorded scope default to **MCU + PPM**. External EEPROM snapshots open
the EEPROM restore review. A paired EEPROM backup retains both copies and
its original handset binding.

**Recipe → Prepare write** on a firmware recipe uses the active handset.
Without an active handset the board picker lists matching boards first and
marks other models **CROSS-FLASH**. Starting from a handset opens the recipe
picker. **Prepare write** stages the selected data for identity review.
**Compose** explicitly creates a provisioned snapshot. Check the target,
Base and scope in the main window before **Write**.

FIASCO recipes offer **MCU only**, **PPM only** and **MCU + PPM**, then
a component picker with the detected version and PPM pack code. With
**MCU + PPM**, choose **No EEPROM** to preserve the handset settings.
To prepare a full image, select a FIASCO EEPROM component or a compatible
in-flash EEPROM recipe. The identity choice applies to the assembled
image. Partial snapshots remember their write scope and show `not-run`
for the full-image audit.

The library tree remembers its
expansion/selection/scroll position when reopened, labels recipes with a
leading `[format]` tag and path relative to the model/code branch, and lets
the detail pane scroll for long package lists. The CLI shape uses `board
compose COBBA --recipe ID -o FILE --fiasco-scope program|mcu|ppm
--fiasco-pack PACK --fiasco-version VERSION --eeprom-recipe
none|fiasco|RECIPE_ID`. **Handset → Compare revisions** compares two identity
revisions on the board field-by-field (IMEI, original IMEI, COBBA, MSID,
Flash CRC, security code, SIMlock and per-field provenance); the CLI form is
`dct3 board identity-diff COBBA BEFORE_REV AFTER_REV [--store DIR]`.
The CLI equivalents are
`dct3 board compose COBBA --recipe ID --source-snapshot SNAPSHOT -o FILE`,
`dct3 eeprom view|diff|edit --model M ...`, and `dct3 image view|diff|edit
--model M ...`. In-flash and EEPROM edits accept `--cobba HEX` or `--msid HEX`
for identity, `--flash-crc HEX` to override the derived flash seed, and
`--simlock-slot INDEX:48HEX` to replace one 24-byte SIMlock pair slot;
view/diff accept `--cobba HEX`/`--msid HEX` to decode encoded identity
fields.
