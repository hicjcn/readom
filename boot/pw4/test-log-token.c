/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "log-token.h"

static void test_accepted(void)
{
    static const char *const lines[] = {
        "run.abc123-1\n",
        "run.ABCxyz-2\n",
        "run.000000-3\n",
        "run.Zz9Zz9-1\n",
    };
    char token[13];

    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        assert(pw4_parse_log_token(lines[i], 13, token));
        assert(strlen(token) == 12);
        assert(!memcmp(token, lines[i], 12));
    }
}

static void test_rejected(void)
{
    static const char *const lines[] = {
        "",                    /* no marker at all */
        "run.abc123-1",        /* no newline */
        "run.abc123-1\n\n",    /* two lines */
        "run.abc123-0\n",      /* attempt outside 1..3 */
        "run.abc123-4\n",
        "run.abc12-1\n",       /* short random part */
        "run.abc1234-1\n",     /* long random part */
        "run.abc12.-1\n",      /* not alphanumeric */
        "run.abc 12-1\n",
        "run.abc123_1\n",      /* dash in the wrong place */
        "run-abc123-1\n",
        "RUN.abc123-1\n",      /* prefix is case-sensitive */
        "run.abc123-1\r\n",    /* CRLF is not what the stock script writes */
    };
    char token[13];

    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i)
        assert(!pw4_parse_log_token(lines[i], strlen(lines[i]), token));
    assert(!pw4_parse_log_token("run.abc123-1\n", 12, token));
    assert(!pw4_parse_log_token("run.abc123-1\0", 13, token));
    assert(!pw4_parse_log_token("run.abc123-1\n", 14, token));
}

int main(void)
{
    test_accepted();
    test_rejected();
    puts("PW4 runtime log token accepts only the stock marker and rejects everything else");
    return 0;
}
