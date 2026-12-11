#include "content_paths.h"
#include "stubs.h"
#include "ppu_recomp.h"
#include "rpcn/content_identity.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <string_view>
namespace fs = std::filesystem;
extern "C" {
void cellGame_init_from_paramsfo(const char*);
const char* cellGame_get_title_id();
const char* cellGame_get_hdd_title_id();
void cellfs_set_root_path(const char*);
void cellfs_add_path_mapping(const char*, const char*);
int cellfs_translate_path(const char*, char*, size_t);
void sys_fs_translate_path(const char*, char*, int);
int edat_is_npd(const char*);
const char* edat_resolve(const char*, char*, size_t);
extern const char* ppu_vfs_root;
}
static std::string vfs_storage;
static fs::path campaign_elf,campaign_assets;
static std::future<std::optional<std::array<uint8_t,32>>> campaign_hash_task;
static std::optional<std::array<uint8_t,32>> campaign_hash;
static bool campaign_hash_finished=false;
std::optional<std::array<uint8_t,32>> tank_battles_campaign_identity() {
    if(campaign_hash_finished)return campaign_hash;
    if(!campaign_hash_task.valid()) {
        if(campaign_elf.empty())return {};
        campaign_hash_task=std::async(std::launch::async,[elf=campaign_elf,assets=campaign_assets]() -> std::optional<std::array<uint8_t,32>> {
            try {
                tb::rpcn::campaign::ContentHash hash;
                const std::array names{"EBOOT.elf","assets_common.edat","assets_ps3.edat","constants_override.edat","version.edat","assets_images.edat","assets_sound.edat"};
                std::array<uint8_t,65536> buffer{};
                for(const auto name:names) {
                    const auto path=std::string_view(name)=="EBOOT.elf"?elf:assets/name;
                    const auto size=fs::file_size(path);const auto stamp=fs::last_write_time(path);
                    hash.update({reinterpret_cast<const uint8_t*>(name),std::strlen(name)+1});
                    std::array<uint8_t,8> length{};for(unsigned n=0;n<8;++n)length[n]=uint8_t(size>>(56-8*n));hash.update(length);
                    std::ifstream stream(path,std::ios::binary);if(!stream)return {};
                    uint64_t count=0;
                    while(stream.read(reinterpret_cast<char*>(buffer.data()),buffer.size()) || stream.gcount()) {
                        count+=stream.gcount();hash.update(std::span(buffer).first(size_t(stream.gcount())));
                    }
                    if(stream.bad() || count!=size || fs::file_size(path)!=size || fs::last_write_time(path)!=stamp)return {};
                }
                return hash.finish();
            } catch(const fs::filesystem_error&) {return {};}
        });
        return {};
    }
    if(campaign_hash_task.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        campaign_hash=campaign_hash_task.get();campaign_hash_finished=true;
    }
    return campaign_hash;
}
static void default_env(const char* key, const std::string& value) {
    if (const char* existing = getenv(key); existing && *existing) return;
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}
static std::string configured(const char* key, const fs::path& fallback) {
    default_env(key, fallback.string());
    return fs::absolute(fs::path(getenv(key))).lexically_normal().string();
}
bool tank_battles_init_content(const char* elf) {
    fs::path sfo;
    if (const char* path = getenv("PS3_PARAM_SFO"); path && *path) sfo = path;
    else { const auto folder=fs::path(elf).parent_path();
           sfo=(folder.filename()=="USRDIR" ? folder.parent_path() : folder)/"PARAM.SFO"; }
    std::error_code error;
    if (!fs::is_regular_file(sfo, error)) {
        fprintf(stderr, "[content] Missing PARAM.SFO: %s\n", sfo.string().c_str());
        return false;
    }
    sfo = fs::absolute(sfo).lexically_normal();
    cellGame_init_from_paramsfo(sfo.string().c_str());
    const char* id = cellGame_get_title_id();
    if (!id || std::string(id) == "BLES00000") {
        fprintf(stderr, "[content] Could not initialize title metadata\n"); return false;
    }
    if (const char* expected = getenv("TB_EXPECTED_TITLE_ID"); expected && strcmp(expected, id)) {
        fprintf(stderr, "[content] PARAM.SFO title does not match configured title\n"); return false;
    }
    const auto title = sfo.parent_path();
    campaign_elf=fs::absolute(fs::path(elf)).lexically_normal();campaign_assets=title/"USRDIR";
    const auto hdd = cellGame_get_hdd_title_id() ? title.parent_path().parent_path() : title/"gamedata/dev_hdd0";
    vfs_storage = configured("PS3_VFS_ROOT", title);
    ppu_vfs_root = vfs_storage.c_str();
    const auto hdd0 = configured("PS3_HDD0_ROOT", hdd);
    const auto data = configured("PS3_GAMEDATA_ROOT", fs::path(hdd0).parent_path());
    const auto hdd1 = configured("PS3_HDD1_ROOT", fs::path(data) / "dev_hdd1");
    const auto flash = configured("PS3_DEV_FLASH", fs::path(data) / "dev_flash");
    default_env("PS3_BOOT_PATH", cellGame_get_hdd_title_id()
                ? "/dev_hdd0/game/" + std::string(id) + "/USRDIR/EBOOT.BIN"
                : "/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN");
    // Configure the generic C layer too: its defaults bypass the PPU/syscall mounts.
    cellfs_set_root_path((title / "USRDIR").string().c_str());
    cellfs_add_path_mapping("/dev_hdd0/", hdd0.c_str());
    cellfs_add_path_mapping("/dev_hdd1/", hdd1.c_str());
    cellfs_add_path_mapping("/dev_bdvd/", vfs_storage.c_str());
    cellfs_add_path_mapping("/app_home/", (title / "USRDIR").string().c_str());
    cellfs_add_path_mapping("/dev_flash/", flash.c_str());
    cellfs_add_path_mapping("/dev_usb000/", (fs::path(data) / "dev_usb000").string().c_str());
    fprintf(stderr, "[content] title=%s hdd=%d boot=%s\n", id,
            cellGame_get_hdd_title_id() != nullptr, getenv("PS3_BOOT_PATH"));
    return true;
}
extern "C" void tb_sdk_ps3_hle_call(uint32_t, ppu_context*);
static void asset_available(uint32_t nid, ppu_context* context) {
    const auto path_ea = static_cast<uint32_t>(context->gpr[4]);
    tb_sdk_ps3_hle_call(nid, context);
    if (static_cast<uint32_t>(context->gpr[3]) != 0 || !path_ea) return;
    char path[1024]; size_t length = 0;
    for (; length + 1 < sizeof path; ++length) {
        path[length] = static_cast<char>(vm_read8(path_ea + length));
        if (!path[length]) break;
    }
    if (length + 1 >= sizeof path) return;
    char host[1200], cache[1200];
    sys_fs_translate_path(path, host, sizeof host);
    if (!edat_is_npd(host)) return;
    const char* plain = edat_resolve(host, cache, sizeof cache);
    if (plain == host) return; // Resolver did not provide a plaintext cache.
    // The C file layer does not call edat_resolve. Adopt only the verified
    // plaintext cache after the game's own availability call registered its key.
    // Linux source-copy override validates completed caches; decryptions verify blocks.
    cellfs_add_path_mapping(path, plain);
    char actual[1200];
    if (cellfs_translate_path(path, actual, sizeof actual) != 0 || strcmp(actual, plain))
        fprintf(stderr, "[content] EDAT mapping capacity exhausted: %s\n", path);
}
static void available1(ppu_context* context) { asset_available(0xAD218FAFu, context); }
static void available2(ppu_context* context) { asset_available(0xF042B14Fu, context); }
void tank_battles_register_asset_overrides() {
    tank_battles_register_override(0xAD218FAFu, available1);
    tank_battles_register_override(0xF042B14Fu, available2);
}
