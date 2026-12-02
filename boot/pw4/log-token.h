/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_LOG_TOKEN_H
#define READOM_PW4_LOG_TOKEN_H

#include <stddef.h>
#include <string.h>

/* The stock preflight writes one token and a newline. The RAM kernel must
 * accept exactly that shape and nothing else: this is the only thing that
 * authorises it to create a file on the user's volume. */
static inline int pw4_parse_log_token(const char *line, size_t size, char token[13])
{
    size_t i;

    if (size != 13 || memcmp(line, "run.", 4) || line[10] != '-' ||
        line[11] < '1' || line[11] > '3' || line[12] != '\n')
        return 0;
    for (i = 4; i < 10; ++i)
        if (!((line[i] >= '0' && line[i] <= '9') || (line[i] >= 'a' && line[i] <= 'z') ||
              (line[i] >= 'A' && line[i] <= 'Z')))
            return 0;
    memcpy(token, line, 12);
    token[12] = '\0';
    return 1;
}

#endif
