# 0005 · Statement continuation

**Accepted** · 13 December 2026 · Nex Draft 0.2

## Context

Nex has no statement terminator. The [reference](../language/reference.md#punctuation) says one statement sits on each line and lists in prose where a statement continues: inside call arguments and array literals, after an unfinished operator, before a chained dot and through a declaration awaiting its body. A lexer cannot apply that list as written. It needs a rule it can check from the bracket stack and the neighbouring tokens. One case collides. A line that starts with `.` can continue a call chain (`.len`) or begin a match arm (`.missing => 1`). Slice 3 builds the lexer and the conformance corpus needs the boundaries, so the rule is fixed now and written into the [grammar](../language/reference.md#newlines-and-statement-continuation).

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| Where does a statement end? | A newline ends a complete statement. There is no semicolon | One statement per line. `;` appears only in `[T; n]`. A closing brace or end of file also finishes a statement |
| Where does a newline not end a statement? | Inside `(` or `[`. After a binary operator, `,`, `.`, `->`, `=>`, `=`, `:` or `from`. Before a line whose first token is `.` and which is not a match arm | A call can list its arguments one per line. An operator at the end of a line continues. An operator at the start of the next line does not, so `a` followed by `+ b` is two lines and a syntax error |
| A line that starts with `.` inside a match body | It begins an arm, except directly after `=>`, where the `=>` continuation rule wins and the line is the arm body | A chain cannot continue on its own line directly inside a match arm. Put the chain in parentheses, in a block arm or on the arm's line. `.a =>` followed by a line that starts with `.some(1)` is one arm |
| Which tokens are binary operators here? | Every binary operator token: the arithmetic and comparison operators, `&&`, the disjunction (two vertical bars), assignment and compound assignment, `..` and `catch`. The one exception is `>`, see the next row | The grammar lists them in its newline rule 4. The list is closed. `else`, `catch` and `from` cannot start a continuation line |
| A line that ends with `>` | It ends the statement. `>` is not a continuation token | `type Bytes = View<u8>` ends cleanly. A comparison cannot break after `>`. Write it on one line, put it in parentheses or swap the operands. A line also cannot start with `>`, so a type argument list has no form with its closing `>` on its own line |
| A declaration header continued on the next line | A newline is allowed before `->` and before `throws` in a function signature, and nowhere else in it | `select_field` and `add` parse as written. A line cannot start with `from`, and the body `{` stays on the signature's last line |
| A line starting with `.` after `return` or `throw` | The line joins, because a leading `.` always continues the previous line outside a match body | `return` followed by `.x` on the next line is `return .x`. A bare `return` can therefore not be followed by a line that starts with `.` |
| Who decides? | The lexer, from the bracket stack, the previous token and the next token. It emits an `NL` token for every line break that no rule suppresses. The parser sees `NL` only where the grammar accepts it | The same rules apply to LF and CRLF files. Blank lines and comment-only lines collapse into one `NL`. No `NL` follows `{` or precedes `}` |

## Alternatives and follow-up

Semicolons would remove every ambiguity, but the reference already commits to one statement per line. Go-style insertion, where a newline ends a statement after any token that can end one, gives similar results. It would also continue after `in`, `as`, `let` and similar words that the ruling does not list, and it needs the same exception for `>`. The explicit list of tokens that continue is shorter to test against the corpus. Letting a leading operator continue the previous line (`+ b` on its own line) was rejected. `-` and `!` can begin an expression, so a lexer could not tell a continuation from a new statement. Letting the parser decide whether a newline matters was rejected because the result depends on grammar state a reader cannot see on the page. Allowing `else` on its own line was rejected. The list stays closed, and `} else {` is the one spelling.

A formatter should break long expressions after the operator and never before it.

## Resolved cases

Four cases were not settled by the original ruling. Each was resolved when the grammar was reviewed, and each is now a row in the table above.

**Trailing `>`.** The ruling continues a line after any binary operator, and `>` is the greater-than operator. The reference also writes `type Bytes = View<u8>`, where a trailing `>` closes a type argument list. A lexer cannot tell the two apart without parsing, and a continuing `>` would join the declaration after `type Bytes = View<u8>` to it. The decision leaves `>` off the continuation list. The alternatives were to let the lexer track type context, which couples it to the parser, or to forbid breaking after any comparison.

**Declaration headers.** The ruling lists `->` at the end of a line, and the reference adds "through a declaration awaiting its body". `Nex.md` starts continuation lines with `->` (`select_field`) and with `throws` (`add`). The decision is a parser rule. A `fn` signature accepts an `NL` before `->` and before `throws`. It does not accept one before `from`, and it does not accept `{` on the line after the signature. The evidence in the documents covers only the first two. A lexer rule that adds `->` and `throws` to the tokens that join a line to the one before was considered. It was not adopted, because the rule belongs to declaration headers and nowhere else.

**A line after `=>` that starts with `.`.** The ruling says a line starting with `.` in a match body always begins an arm. It also says a newline after `=>` does not end the arm. They overlap on `.a =>` followed by a line that starts with `.some(1)`. The `=>` rule applies first. Without that order, `.some(1)` would read as a second arm with no `=>`, and an arm body could never start with a contextual case on its own line. The table says "except directly after `=>`".

**A leading `.` after `return` or `throw`.** Rule 5 of the grammar joins any line that starts with `.` to the previous line outside a match body, whatever the previous token was. So a `return` or `throw` takes the next line as its operand when that line starts with `.`. This is a surprise only for a bare `return`, which cannot be followed by a line that starts with `.`. No statement starts with `.`, so nothing else is lost. The reference lists both forms among its accepted examples.

## Verification

Test the lexer rules in slice 3, one case for each of the five newline rules, each in LF and CRLF form. Include a `match` nested in call arguments, `match x catch { fallback() } {` followed by the arm `.a => 1` and then `}`, two `match` heads in one statement, a block arm whose body continues a chain with a leading dot, a line ending in `>` and a signature with `->` and `throws` on their own lines, and the rejected line `x catch { fallback() } + 1` next to its fix `(x catch { fallback() }) + 1`. Run the grammar's accept and reject lines through the parser as well. The slice 1 check is a hand derivation of every `Nex.md` example, recorded in the reference's worked-parses table. No lexer exists yet, so no result is claimed beyond that derivation. The conformance corpus gets programs for the continuation edge cases when the corpus step selects them.
