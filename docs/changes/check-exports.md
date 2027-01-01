# `nex check` reports the `@export(C)` rules

Source: [ADR 0035](../decisions/0035-c-exports.md). The owner chose NX1004 alone on 1 January 2027.

## Changed

- `rules`: `nex check` reports each NX1004 that `nex build` reports. Given `@export(C) fn hidden() {}`, when checked, then it is NX1004 at the name and the exit status is 1. With `--emit`, no form is printed.
- `limits`: `nex check` reports no NX1001 for an export. Given `@export(C) pub fn f(x: bool) {}`, when checked, then it is accepted, and `nex build` still reports NX1001.

## Design

`lower::check_exports` runs the export pass of the lowering with the build off, so that it reports the rules and records nothing. The driver runs it after the ownership check passes.

## Rollback

Revert the commit.
