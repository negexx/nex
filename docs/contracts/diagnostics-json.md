# Diagnostics and `nex check` output

Status: stable interface, added with slice 2. The checker that produces diagnostics grows in slices 3 to 8. This file fixes how a diagnostic is shaped, how it is written as text and as JSON, and what `nex check` prints and returns, so that editors, scripts and the conformance runner can rely on it from the first slice.

The machine-readable form is [`diagnostics.schema.json`](diagnostics.schema.json) (JSON Schema draft-07). The tests validate real `nex check --json` output against it. Codes come from the [registry](diagnostic-codes.md) ([ADR 0004](../decisions/0004-diagnostic-codes.md)). Messages and help text may change between releases. Codes may not.

## A diagnostic

| Part | Meaning |
|---|---|
| code | `NX` and four digits, as registered. The only part a tool should match on |
| severity | `error`, `warning` or `note` |
| message | One sentence for a person |
| primary location | The place the diagnostic is about: a byte range in a source file, or only a file path when the file could not be read |
| related locations | Zero or more other byte ranges, each with its own message, for example where a conflicting view starts |
| help | Optional advice for a person |

Locations are byte ranges of an immutable source snapshot. A range is half open, so its end is the position just after its last byte, and an empty range marks a point.

## Positions

A position has three numbers.

- `offset`: the byte offset from the start of the file, counting from 0. A byte order mark counts its three bytes.
- `line`: counting from 1. A line ends with LF or CR LF. A CR that is not followed by LF does not end a line.
- `column`: counting from 1, in code points (Unicode scalar values), not bytes or display cells. A byte order mark at the start of the file takes no column. An offset inside a multi-byte sequence has the column of the code point that contains it. Malformed bytes that are not part of a code point add no column.

## JSON document

`nex check --json` writes exactly one JSON document and a final LF to standard output, in UTF-8, and nothing else there.

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "invalid UTF-8 byte sequence",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 14, "line": 2, "column": 5 },
          "end": { "offset": 15, "line": 2, "column": 6 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
```

- `schema_version` is the integer 1. Any change to the shape of the document, including an added field, makes it 2. A client compares it for equality and refuses a version it does not know.
- Every object has exactly the members the schema lists. `related` is always an array and `help` is always present, as a string or `null`.
- `location.path` is the path as the user gave it, or `null` when the span could not be resolved. `location.range` is `null` when the diagnostic is about a file as a whole (an unreadable file) or when the span could not be resolved.
- Strings are valid UTF-8. A byte in a message or path that is not valid UTF-8 is written as U+FFFD, and control characters are escaped, so the document is always valid JSON.
- Diagnostics are listed in the order the checker reports them. A check with no problems gives `"diagnostics": []`.

## Text

The text form is for people and is not a stable interface beyond what is stated here. It follows the layout the tests pin, in the style of `rustc`.

```text
error[NX0101]: invalid UTF-8 byte sequence
 --> src/a.nex:2:5
  |
2 | let �( = 1
  |     ^
note: first use
 --> src/b.nex:1:1
  |
1 | x
  | ^
  = help: replace the byte
```

The code line shows the source with malformed bytes and control characters replaced by U+FFFD, so a source file cannot inject terminal escapes. The carets line up under the range on its first line, and a range that continues past the end of that line is marked to the end of that line. The line numbers share one width. A diagnostic about a whole file has an arrow line with only the path and no snippet.

## `nex check`

`nex check [--json] <file>` reads one file and reports its diagnostics.

| Part | Behaviour |
|---|---|
| Standard output | With `--json`, the document above. Without it, nothing |
| Standard error | Without `--json`, the text of every diagnostic. A usage error message. Nothing else |
| Exit status | `0` when no diagnostic has severity `error`, `1` when one does, `2` for a usage error (no file, an unknown option, more than one file). A usage error writes no JSON document |

In slice 2 the checker only reads the file and checks that it is valid UTF-8, so the document is empty for a readable, well-formed file.

## Source input errors

These are the group 00 codes of the [registry](diagnostic-codes.md).

| Code | When | Primary location | Message |
|---|---|---|---|
| NX0001 | The file does not exist, is a directory or cannot be read | The path as given, no range | `cannot read <path>: <reason from the operating system>` |
| NX0002 | The file is 4 GiB or more, so a byte offset would not fit 32 bits | The path as given, no range | `<path> is too large: <size> bytes, the limit is 4294967295` |

Malformed UTF-8 in a file that was read is NX0101, reported at the lead byte of the first ill-formed sequence (or at the stray byte itself), with a range of one byte. Slice 3's lexer reports the same code at the same place, and `nex check` stops reporting it from the source reader once the lexer does. `corpus_lint` and the conformance runner match a diagnostic by code and line only, never by message.
