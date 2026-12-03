# Page format (experimental, version 1)

Every serialized page is exactly 4,096 bytes. The first 16 bytes are a header;
the remaining 4,080 bytes are data. Multi-byte header integers use big-endian
byte order. The format is experimental and may change before persistent files
need backward compatibility.

| Byte offsets | Size | Field | Value or meaning |
|---|---:|---|---|
| 0–3 | 4 | Magic | ASCII `PAGE` (`0x50414745`) |
| 4–5 | 2 | Format version | `1` |
| 6–7 | 2 | Header size | `16` |
| 8–15 | 8 | Page ID | Unsigned 64-bit identifier |
| 16–4095 | 4,080 | Data | Full fixed-size byte area |

`Page::read` and `Page::write` use offsets relative to the data area, so offset
zero refers to serialized byte 16. They reject requests beyond the data area
with `std::out_of_range`; an empty request at offset 4,080 is valid.

`Page::deserialize` rejects input of any other length, magic, version, or header
size with `std::invalid_argument`. It copies the input into an owned `Page`;
`serialize` returns an owned byte array. No pointer or view into a page's
internal storage is returned. Version 1 has no checksum or partial-data length.
