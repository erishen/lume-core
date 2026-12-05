/* P20-1 minimal prototype: fmt_cents(cents: int, decimals: int): string
 * Semantics under test — i64 cents in, fixed-decimal string out, NO float
 * in the money path. Sign/zero-pad/split handled in integer domain. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>

/* returns 0 on success; rejects decimals<0 or >6; magnitude via unsigned
 * to survive LLONG_MIN; decimals clamped per-call by caller policy later */
static int fmt_cents(int64_t cents, int decimals, char *out, size_t cap)
{
    if (decimals < 0 || decimals > 6) return -1;
    uint64_t mag = (cents < 0) ? (uint64_t)(-(cents + 1)) + 1 : (uint64_t)cents; /* LLONG_MIN-safe */
    int neg = cents < 0;
    char digits[24];
    int n = 0;
    if (mag == 0) digits[n++] = '0';
    while (mag > 0) { digits[n++] = (char)('0' + (mag % 10)); mag /= 10; }
    /* digits[] is little-endian; build output big-endian */
    size_t need = (size_t)(neg ? 1 : 0) + (size_t)n + (decimals > 0 ? (size_t)decimals + 1 : 0) + 1;
    if (need > cap) return -2;
    size_t o = 0;
    if (neg) out[o++] = '-';
    int total = n;
    if (decimals > 0 && total <= decimals) total = decimals + 1; /* ensure at least one integer digit */
    int emitted = 0;
    for (int i = total - 1; i >= 0; i--) {
        if (decimals > 0 && emitted == total - decimals) out[o++] = '.';
        out[o++] = (i < n) ? digits[i] : '0';
        emitted++;
    }
    out[o] = '\0';
    return 0;
}

static int fails = 0;
static void expect(int64_t c, int d, const char *want)
{
    char buf[64];
    int rc = fmt_cents(c, d, buf, sizeof buf);
    if (rc != 0) { printf("FAIL rc=%d  cents=%" PRId64 " d=%d\n", rc, c, d); fails++; return; }
    int ok = strcmp(buf, want) == 0;
    printf("%s fmt_cents(%20" PRId64 ", %d) = %-24s (want %s)\n", ok ? "ok  " : "FAIL", c, d, buf, want);
    if (!ok) fails++;
}

int main(void)
{
    expect(0,        2, "0.00");
    expect(5,        2, "0.05");           /* single digit -> zero-pad frac */
    expect(50,       2, "0.50");
    expect(500,      2, "5.00");
    expect(1234,     2, "12.34");
    expect(1000000000000, 2, "10000000000.00"); /* 13 digits, no float drift */
    expect(9223372036854775807LL, 2, "92233720368547758.07"); /* LLONG_MAX */
    expect(-9223372036854775807LL-1, 2, "-92233720368547758.08"); /* LLONG_MIN, unsigned magnitude */
    expect(-5,       2, "-0.05");
    expect(-1234,    2, "-12.34");
    expect(1234,     0, "1234");            /* decimals=0 -> no dot */
    expect(1234,     1, "123.4");
    expect(1234,     3, "1.234");
    expect(0,        0, "0");
    expect(7,        6, "0.000007");        /* sub-cent precision (rates/fees) */
    if (fmt_cents(1, 7, (char[64]){0}, 64) == -1) printf("ok   decimals=7 rejected\n"); else { printf("FAIL decimals=7 accepted\n"); fails++; }
    if (fmt_cents(1, -1, (char[64]){0}, 64) == -1) printf("ok   decimals=-1 rejected\n"); else { printf("FAIL decimals=-1 accepted\n"); fails++; }
    printf("----\n%s (%d failures)\n", fails == 0 ? "ALL PASS" : "FAILURES", fails);
    return fails != 0;
}
