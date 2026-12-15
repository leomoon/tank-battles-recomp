#include "diagnostics_policy.h"
#include "execution_policy_api.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <mutex>
#include <set>
#include <tuple>
#include <string>
#include <cstring>

extern "C" void tb_rsx_texture_capture(uint32_t location, uint32_t offset, uint32_t format,
    uint32_t width, uint32_t height, uint32_t pitch, const void* raw, uint32_t raw_bytes,
    const void* decoded, uint32_t row_bytes, uint32_t rows)
{
#if !TB_DEVELOPER_DIAGNOSTICS
    return;
#endif

    static const char* directory = tb_runtime_getenv("TB_RSX_TEXTURE_CAPTURE");
    if (!directory || !*directory || !raw || !decoded || !width || !height || width > 2048 || height > 2048 || raw_bytes > (16u << 20)) return;
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    // Optional scene arming avoids spending the startup limit on menu textures.
    // A new label resets the bounded set. Include bytes so reused addresses can
    // be captured again after an upload changes their contents.
    static std::string scene;
    static std::set<std::tuple<uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t>> seen;
    const char* arm = tb_runtime_getenv("TB_RSX_TEXTURE_CAPTURE_ARM");
    if (arm && *arm) {
        char label[49] = {}, request_path[4096];
        snprintf(request_path, sizeof request_path, "%s", arm);
        FILE* request = fopen(request_path, "r");
        if (!request) return;
        const int count = fscanf(request, "%48s", label);
        fclose(request);
        if (count != 1) return;
        for (const char* c=label; *c; ++c)
            if (!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||*c=='-')) return;
        if (scene != label) { scene=label; seen.clear(); }
    }
    if (!row_bytes || !rows || uint64_t(row_bytes)*rows > (16u << 20)) return;
    uint64_t hash=14695981039346656037ull;
    for (uint32_t i=0;i<raw_bytes;++i) {hash^=static_cast<const uint8_t*>(raw)[i];hash*=1099511628211ull;}
    for (uint64_t i=0;i<uint64_t(row_bytes)*rows;++i) {hash^=static_cast<const uint8_t*>(decoded)[i];hash*=1099511628211ull;}
    const auto key=std::make_tuple(location,offset,format,width,height,hash);
    if (seen.size()>=96 || !seen.insert(key).second) return;
    std::string destination=directory;
    // The portable runner precreates this scene directory before arming it.
    if (arm && *arm) destination += "/"+scene;
    char path[4096];
    const auto n = static_cast<unsigned>(seen.size());
    const unsigned base = format & 0x9f;
    if (base >= 0x86 && base <= 0x88) {
        snprintf(path, sizeof(path), "%s/texture-%03u-%08x.dds", destination.c_str(), n, offset);
        if (FILE* file = fopen(path, "wb")) {
            uint32_t header[32] = {0x20534444,124,0x81007,height,width,row_bytes*rows,0,1};
            header[19]=32; header[20]=4;
            header[21]=base==0x86 ? 0x31545844 : base==0x87 ? 0x33545844 : 0x35545844;
            header[27]=0x1000;
            fwrite(header,1,sizeof(header),file); fwrite(decoded,row_bytes,rows,file); fclose(file);
        }
    }
    if (rows == height && row_bytes == width * 4) {
        snprintf(path, sizeof(path), "%s/texture-%03u-%08x.rgba", destination.c_str(), n, offset);
        if (FILE* file=fopen(path,"wb")) { fwrite(decoded,row_bytes,rows,file); fclose(file); }
        snprintf(path, sizeof(path), "%s/texture-%03u-%08x.ppm", destination.c_str(), n, offset);
        if (FILE* file = fopen(path, "wb")) {
            fprintf(file, "P6\n%u %u\n255\n", width, height);
            const auto* rgba = static_cast<const unsigned char*>(decoded);
            for (uint32_t i = 0; i < width * height; ++i) fwrite(rgba + i * 4, 1, 3, file);
            fclose(file);
        }
    }
    snprintf(path, sizeof(path), "%s/texture-%03u-%08x.raw", destination.c_str(), n, offset);
    if (FILE* file = fopen(path, "wb")) { fwrite(raw, 1, raw_bytes, file); fclose(file); }
    snprintf(path, sizeof(path), "%s/textures.jsonl", destination.c_str());
    if (FILE* file = fopen(path, "a")) {
        fprintf(file, "{\"n\":%u,\"location\":%u,\"offset\":%u,\"format\":%u,\"width\":%u,\"height\":%u,\"pitch\":%u,\"raw_bytes\":%u}\n",
            n,location,offset,format,width,height,pitch,raw_bytes);
        fclose(file);
    }
}
