# 0005 · Statement continuation

**Accepted** · 13 December 2026 · Nex Draft 0.2

## Context

Nex has no statement terminator. The [reference](../language/reference.md#punctuation) says one statement sits on each line and lists in prose where a statement continues: inside call arguments and array literals, after an unfinished operator, before a chained dot and through a declaration awaiting its body. A lexer cannot apply that list as written. It needs a rule it can check from the bracket stack and the neighbouring tokens. One case collides. A line that starts with `.` can continue a call chain (`.len`) or begin a match arm (`.missing => 1`). Slice 3 builds the lexer and the conformance corpus needs the boundaries, so the rule is fixed now and written into the [grammar](../language/reference.md#newlines-and-statement-continuation).

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| Where does a statement end? | A newline ends a complete statement. There is no semicolon | One statement per line. `;` appears only in `[T; n]`. A closing brace or end of file also finishes a statement |
| Where does a newline not end a statement? | Inside `(` or `[`. After a binary operator, `,`, `.`, `->`, `=>`, `=`, `:` or `from`. Before a line whose first token is `.` and which is not a match arm | A call can list its arguments one per line. An operator at the end of a line continues. An operator at the start of the next line does not, so `a` followed by `+ b` is two lines and a syntax error |
| A line that starts with `.` inside a match body | It always begins an arm | A chain cannot continue on its own line directly inside a match arm. Put the chain in parentheses, in a block arm or on the arm's line |
| Which tokens are binary operators here? | Every binary operator token: the arithmetic and comparison operators, `&&`, the disjunction (two vertical bars), assignment and compound assignment, `..` and `catch`. The one exception is `>`, see the open case | The grammar lists them in its newline rule 4. The list is closed. `else`, `catch` and `from` cannot start a continuation line |
| Who decides? | The lexer, from the bracket stack, the previous token and the next token. It emits an `NL` token for every line break that no rule suppresses. The parser sees `NL` only where the grammar accepts it | The same rules apply to LF and CRLF files. Blank lines and comment-only lines collapse into one `NL`. No `NL` follows `{` or precedes `}` |

## Alternatives and follow-up

Semicolons would remove every ambiguity, but the reference already commits to one statement per line. Go-style insertion, where a newline ends a statement after any token that can end one, gives similar results. It would also continue after `in`, `as`, `let` and similar words that the ruling does not list, and it needs the same exception for `>`. The explicit list of tokens that continue is shorter to test against the corpus. Letting a leading operator continue the previous line (`+ b` on its own line) was rejected. `-` and `!` can begin an expression, so a lexer could not tell a continuation from a new statement. Letting the parser decide whether a newline matters was rejected because the result depends on grammar state a reader cannot see on the page. Allowing `else` on its own line was rejected. The list stays closed, and `} else {` is the one spelling.

A formatter should break long expressions after the operator and never before it.

## Open case

These cases are not settled by the ruling. The grammar uses a provisional reading for each, listed here, and a maintainer should confirm or replace it.

### Trailing `>`

The ruling continues a line after any binary operator, and `>` is the greater-than operator. The reference also writes `type Bytes = View<u8>`, where a trailing `>` closes a type argument list. A lexer cannot tell the two apart without parsing. If `>` continued a line, the declaration after `type Bytes = View<u8>` would join it. The provisional reading leaves `>` off the continuation list, so a line that ends with `>` always ends the statement. A comparison then cannot break after `>`. Write it on one line, put it inside parentheses, or swap the operands. The alternatives are to let the lexer track type context, which couples it to the parser, or to forbid breaking after any comparison.

### Declaration headers

The ruling lists `->` at the end of a line. The reference adds "through a declaration awaiting its body". `Nex.md` starts continuation lines with `->` (`select_field`) and with `throws` (`add`), which the ruling's list does not cover. The provisional reading is a parser rule. A `fn` signature accepts an `NL` before `->` and before `throws`. It does not accept an `NL` before `from`, and it does not accept `{` on the line after the signature. Both could be read into "awaiting its body". Options for the maintainer are to keep this reading, to allow `{` on the next line for every declaration, or to move the rule into the lexer by adding `->`, `from` and `throws` to the tokens that join a line to the one before.

### A line after `=>` that starts with `.`

The ruling says a line starting with `.` in a match body always begins an arm. The ruling also says a newline after `=>` does not end the arm. They overlap on `.a =>` followed by a line that starts with `.some(1)`. The provisional reading applies the rule for `=>` first, so the second line is the arm body. Without it, `.some(1)` would be read as a second arm with no `=>`, and a body could never start with a contextual case on its own line.

## Verification

Test the lexer rules in slice 3, one case for each of the five newline rules, each in LF and CRLF form. Include a `match` nested in call arguments, two `match` bodies in one statement and a block arm whose body continues a chain with a leading dot. Run the grammar's accept and reject lines through the parser as well. The slice 1 check is a hand derivation of every `Nex.md` example, recorded in the reference's worked-parses table. No lexer exists yet, so no result is claimed beyond that derivation. The conformance corpus gets programs for the continuation edge cases when the corpus step selects them. The three open cases need a decision before slice 3 freezes the lexer.
