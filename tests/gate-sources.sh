#!/bin/sh
# The files the native-emitter gates scan — one list, sourced by all three.
#
# `spawn-native-gate`, `stream-native-gate` and `sse-native-gate` each assert
# that a builtin has *no* native surface: the name may exist in the front end
# and the interpreter, but it must not appear in an emitter or in the runtime
# that every compiled binary links. Each gate used to carry its own copy of
# the file list, naming src/rt.c and src/codegen_call.c directly.
#
# That went stale the moment both files became indexes over fragments: the
# index stayed clean while the bodies moved to src/rt_*.inc,
# src/cgcall_*.inc and src/llvm_cg_*.inc, so a registration added to a
# fragment would have slipped past all three gates at once — the gate would
# have reported "no spawn token in emitters / rt.c" while the token sat one
# directory away in a file it no longer opened.
#
# Two properties matter here and are checked by the callers' `[ -f ]` loop:
#   * every fragment glob expands (an unmatched glob reaches the loop as its
#     own literal name, so a rename cannot quietly shrink the gate);
#   * the indexes stay in the list, for the declarations they still own.

gate_sources() {
    printf '%s\n' \
        src/rt.c src/codegen_call.c \
        src/llvm_codegen_internal.h src/codegen_scan.c src/llvm_cg_scan.inc \
        src/rt_*.inc src/cgcall_*.inc src/llvm_cg_*.inc
}