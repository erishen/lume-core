/* src/fuzz_target.c — parser fuzzing entry point.
 *
 * Feeds arbitrary bytes through the lexer → parse_program (including its
 * fail-path handling) → the type checker → an IR emitter (the text backend by
 * default, the libLLVM backend when built with -DLUME_FUZZ_LLVM=1). The emitter
 * only runs when the checker came back clean, because that is the only way a
 * program reaches codegen in real use; IR is written to /dev/null so no
 * compiler or link step is involved. The corpus seeded from the hand-written
 * fixtures covers the parser/checker/codegen surface the negative fixtures
 * probe.
 *
 * Two build shapes, one translation unit:
 *
 *   - libFuzzer (Linux or macOS clang): `LLVMFuzzerTestOneInput` is compiled
 *     in on Linux and Apple targets. `-fsanitize=fuzzer` rejects the Windows
 *     GNU targets (x86_64-w64-windows-gnu), so the fuzzer binary is never
 *     built there; CI runs the Linux side via the `fuzz` job in ci.yml, and a
 *     developer on macOS can run the same campaign locally as long as the
 *     clang in use ships libclang_rt.fuzzer_osx: Homebrew's llvm always does,
 *     older CommandLineTools ones do not (the Makefile prefers Homebrew's and
 *     its probe explains the failure when neither can link).
 *
 *   - standalone driver: `-DLUME_FUZZ_DRIVER` compiles a main() that reads
 *     the files named on the command line and pushes each through the same
 *     path. Any compiler can build this shape, so the corpus smoke run works
 *     on Windows too (e.g. mingw gcc), with ASan/UBSan if the toolchain has
 *     them.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "lume.h"
#include "arena.h"
#include "backend.h"

/* Two shapes over the same corpus: the default target drives the text backend
 * (AST -> IR text -> clang), and -DLUME_FUZZ_LLVM=1 drives the libLLVM backend
 * (AST -> module through the C API). The second one is the only automated
 * memory-safety coverage that backend has: `make asan` runs it on a fixed set of
 * fixtures, so anything outside that set was unfuzzed until this target existed.
 * Both write to /dev/null: the toolchain step stays out of scope. */
#if defined(LUME_FUZZ_LLVM) && LUME_FUZZ_LLVM
#include "backend_llvm.h"
#define FUZZ_EMIT_IR backend_llvm_emit_ir
#else
#define FUZZ_EMIT_IR backend_emit_ir
#endif

/* Shared core: one input → one parse+check cycle. Returns 1 when the input
 * parsed (regardless of whether the checker accepted it), 0 on a parse
 * failure. A crash/hang/leak here is the fuzz finding. */
static int lume_fuzz_one(const uint8_t *data, size_t size) {
    /* libFuzzer input is not NUL-terminated; the lexer reads a C string. */
    char *src = malloc(size + 1);
    if (!src) return 0;
    memcpy(src, data, size);
    src[size] = '\0';

    char err[512] = {0};
    Node *prog = parse_program(src, err, sizeof(err));
    if (prog) {
        bool clean = type_check_program(prog, err, sizeof(err));
        /* Feed the checked-but-unsound shapes to the IR emitters too. They are
         * only ever reached for programs the checker accepted, so emitting any
         * other shape would produce crashes nobody can hit; gating on `clean`
         * keeps the signal actionable. IR goes to /dev/null: --compile's
         * toolchain step (rt.o, link) is out of scope here, and writing a file
         * per unit would dominate the runtime. */
        if (clean)
            FUZZ_EMIT_IR("fuzz.lume", prog, NULL, NULL, NULL, 0,
                         "/dev/null", err, sizeof(err));
        arena_reset();     /* the parse/check cycle's only tree */
    }
    type_release_all();    /* Type graph from this cycle (idempotent) */
    free(src);
    return prog != NULL;
}

#if defined(__linux__) || defined(__APPLE__)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    (void)lume_fuzz_one(data, size);
    return 0;
}
#endif

#ifdef LUME_FUZZ_DRIVER
int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <file.lume> ...\n", argv[0]);
        return 2;
    }
    size_t total = 0, ok = 0;
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "cannot open %s\n", argv[i]);
            return 2;
        }
        if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 2; }
        long sz = ftell(f);
        if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 2; }
        uint8_t *buf = malloc((size_t)sz + 1);
        if (!buf) { fclose(f); return 2; }
        size_t got = fread(buf, 1, (size_t)sz, f);
        fclose(f);
        if (got != (size_t)sz) { free(buf); return 2; }
        buf[sz] = 0;
        if (lume_fuzz_one(buf, (size_t)sz)) ok++;
        free(buf);
        total++;
    }
    fprintf(stderr, "fuzz-driver: %zu files, %zu parsed ok, %zu parse-fail\n",
            total, ok, total - ok);
    return 0;
}
#endif
