#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vkd3d_shader.h"
/* hlslc <in.hlsl> <profile> <entry> <out.h> <varname>: HLSL -> DXBC (tpf) as a C array */
int main(int argc, char **argv) {
    if (argc != 6) { fprintf(stderr, "usage\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *src = malloc(n + 1); fread(src, 1, n, f); src[n] = 0; fclose(f);
    struct vkd3d_shader_hlsl_source_info hi = { .type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO,
        .entry_point = argv[3], .profile = argv[2] };
    struct vkd3d_shader_compile_option opt[] = {{ VKD3D_SHADER_COMPILE_OPTION_API_VERSION, VKD3D_SHADER_API_VERSION_2_1 }};
    struct vkd3d_shader_compile_info ci = { .type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO, .next = &hi,
        .source = { src, n }, .source_type = VKD3D_SHADER_SOURCE_HLSL, .target_type = VKD3D_SHADER_TARGET_DXBC_TPF,
        .options = opt, .option_count = 1, .log_level = VKD3D_SHADER_LOG_WARNING, .source_name = argv[1] };
    struct vkd3d_shader_code out = {0}; char *msg = NULL;
    int r = vkd3d_shader_compile(&ci, &out, &msg);
    if (msg && *msg) fprintf(stderr, "%s", msg);
    if (r < 0) { fprintf(stderr, "compile failed %d\n", r); return 1; }
    FILE *o = fopen(argv[4], "w");
    fprintf(o, "// Generated from %s (%s, %s) by vkd3d-shader's HLSL compiler (tools/hlslc).\n", strrchr(argv[1],'/')?strrchr(argv[1],'/')+1:argv[1], argv[2], argv[3]);
    fprintf(o, "static const unsigned char %s[%zu] = {", argv[5], out.size);
    for (size_t i = 0; i < out.size; i++) fprintf(o, "%s0x%02x,", i % 16 ? "" : "\n  ", ((const unsigned char *)out.code)[i]);
    fprintf(o, "\n};\n"); fclose(o);
    return 0;
}
