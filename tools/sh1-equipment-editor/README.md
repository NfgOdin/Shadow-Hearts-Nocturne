# Shadow Hearts 1 Equipment Editor

Standalone HTML editor for Shadow Hearts 1 PS2 memory-card saves.

## COMMON.PKB item-name database

- Expected archive size: 886,912 bytes
- Name-table offset: 0xA2B00
- Entry stride: 32 bytes
- Inventory names: 126

The required entries are:

- 0–63
- 88–149

These must not be treated as 126 consecutive entries.

Known examples:
- Entry 0: Bandanna
- Entry 64: Cotton Shirt
- Entry 88: Thera Leaf
- Entry 149: Tent

## Save format

Save identifier: BASLUS-20347-SH1-04

Save size: 8,192 bytes.

| Data | Offset |
|---|---|
| Weapon flags | 0x80 |
| Armour quantities | 0xB0 |
| Inventory quantities | 0xCE |
| Checksum | 0x1FFC |

Checksum: little-endian 32-bit sum of bytes 0x0000–0x1FFB.

## Memory cards

Supported extensions:
.ps2, .mcr, .mcd, .bin

Expected layouts:
- 8,388,608 bytes: 512-byte pages
- 8,650,752 bytes: 528-byte pages (512 data + 16 spare/ECC)

## Integration status

This contribution provides the existing standalone editor for developer inspection.

Integration into Saves & Media, native file discovery, COMMON.PKB auto-detection and the WebView2 bridge remain proposed follow-up work.

The original editor's save parsing, checksum and ECC routines should be preserved.
