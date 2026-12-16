/* ============================================================================
 * builtins_http_a_ssrf.inc — SSRF gate: private/loopback/metadata address checks
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 *
 * The actual address logic lives in http_ssrf.h so the compiled backends'
 * http_get bridge (src/bridge_native_g_sql_http.inc) shares this one copy:
 * until 2026-12-16 the native bridge read allow_private and never checked
 * anything, so a natively compiled program could reach 127.0.0.1 and the cloud
 * metadata address while the interpreter refused them. The three functions
 * below keep their historical names (call sites in builtins_http_b_url.inc and
 * builtins_http_f_call.inc use them) and are thin aliases of the shared ones.
 * ========================================================================== */

#include "http_ssrf.h"

static bool ip_is_private(const char *ip)
{
    return lume_ssrf_ip_private(ip);
}

static bool host_resolves_private(const char *host)
{
    return lume_ssrf_host_resolves_private(host);
}
