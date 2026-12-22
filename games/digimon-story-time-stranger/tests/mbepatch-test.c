// SPDX-License-Identifier: GPL-3.0-or-later
/* Host test for mbepatch.h: mbepatch-test shop|develop in.mbe out.mbe [vanilla] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mbepatch.h"

int main(int argc, char **argv)
{
    FILE *fp; long n; mb_u8 *in, *out; mb_size outlen, len2;
    static struct mb_file f; static struct mb_job job; static struct th_items items;
    int which = argc > 1 && !strcmp(argv[1], "develop") ? 2 : 1;
    int own = argc > 4 && !strcmp(argv[4], "vanilla") ? 0 : 1;
    if (argc < 4) return 2;
    fp = fopen(argv[2], "rb"); fseek(fp, 0, SEEK_END); n = ftell(fp); rewind(fp);
    in = malloc(n); if (fread(in, 1, n, fp) != (size_t)n) return 1; fclose(fp);
    if (!mb_parse(&f, in, n)) { puts("parse failed"); return 1; }
    /* items stays empty: the theater rows are checked by run-theater-test.py */
    if (!zd_prepare(&f, which, own, &items, &job)) { puts("table not as expected"); return 1; }
    if (!mb_rebuild(&f, &job, NULL, &outlen)) { puts("rebuild (size) failed"); return 1; }
    out = malloc(outlen);
    if (!mb_rebuild(&f, &job, out, &len2) || len2 != outlen) { puts("rebuild failed"); return 1; }
    printf("in %ld bytes, out %llu bytes, rows added %u, flags cleared %u\n", n, outlen, job.nadd, job.cleared);
    fp = fopen(argv[3], "wb"); fwrite(out, 1, outlen, fp); fclose(fp);
    return 0;
}
