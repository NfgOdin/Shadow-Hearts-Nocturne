# Covenant Director's Cut: your own English translation packs

The Director's Cut upgrader translates the Japanese scripts on your PC. If you'd rather use your own hand-written English for some lines, put JSON files in this folder on your machine. Translation packs are made from the game's script, so they stay local: don't commit or share them here.

Each file maps a 16-hex-digit MD5 of the original Shift-JIS line to your English text. Lines are wrapped to 40 columns with `$` as the line break, and engine codes like `%i32`, `%d` and `%s` are kept as they are.

```json
{
  "pack": "my_pack",
  "strings": {
    "0123456789abcdef": "An example line that is long enough$to wrap onto a second line."
  }
}
```
