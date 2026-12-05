/* Standalone regression test for the context-aware cellFsOpen implementation.
 * From the repo root, using the MSVC/clang environment from tools/devenv.cmd,
 * first compile libs/system/cellSysutil.c to build/test_syscache.obj (/c /O2 /MD
 * /D_CRT_SECURE_NO_WARNINGS /Ips3recomp/ps3recomp-master/include), then:
 * clang-cl /std:c++20 /O2 /Gy /Gw /MD /EHsc /D_CRT_SECURE_NO_WARNINGS
 *   /D_CRT_NONSTDC_NO_WARNINGS /Inhl/port/recompiled
 *   /Ips3recomp/ps3recomp-master/include /Ips3recomp/ps3recomp-master/runtime/ppu
 *   ps3recomp/ps3recomp-master/runtime/ppu/tests/test_fs_open.cpp
 *   /c /Fobuild/test_fs_open.obj
 * clang-cl build/test_fs_open.obj build/test_syscache.obj
 *   /Febuild/test_fs_open.exe /link /OPT:REF
 * Run build/test_fs_open.exe with a fresh isolated directory as its argument.
 * Only guest memory, asset resolution and diagnostic dependencies are stubbed;
 * the real handler performs host file I/O in the directory supplied by argv[1]. */
#include "../ppu_fs.cpp"
#include <filesystem>

static uint8_t test_memory[4096];
extern "C" {
uint8_t* vm_base = test_memory;
uint32_t ppu_vm_size = sizeof test_memory;
PPU_THREAD_LOCAL ppu_context* g_active_ctx = nullptr;
volatile unsigned long long g_sctime_arm_us = 0;
volatile uint32_t g_nhl_dyn_ww[8][2] = {};
volatile long g_nhl_dyn_ww_n = 0;
int32_t cellSysCacheMount(char*);
void cellMsgDialog_tick(void) {}
void np_psnr_pump(void) {}
const char* cellGame_get_title_id(void) { return "BLUS31540"; }
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*)) {}
unsigned long long ps3_qpc_us(void) { return 0; }
void ppu_guest_caller(char* out, size_t n) { snprintf(out, n, "test"); }
void ppu_dump_guest_stack(ppu_context*, const char*) {}
void ydkj_host_bt(const char*) {}
void ps3_vfs_ps3game_fallback(char*, size_t) {}
int ps3_sdat_keep_raw(const char*) { return 1; }
const char* edat_resolve(const char* path, char*, size_t) { return path; }
void vm_write8(uint64_t a, uint8_t v) { test_memory[a] = v; }
void vm_write32(uint64_t a, uint32_t v) {
    for (int i = 3; i >= 0; --i) { test_memory[a + i] = (uint8_t)v; v >>= 8; }
}
void vm_write64(uint64_t a, uint64_t v) {
    for (int i = 7; i >= 0; --i) { test_memory[a + i] = (uint8_t)v; v >>= 8; }
}
}

static FILE* open_guest(uint32_t flags, bool expect_success = true)
{
    ppu_context ctx{};
    ctx.gpr[3] = 128;
    ctx.gpr[4] = flags;
    ctx.gpr[5] = 256;
    cellFsOpen(&ctx);
    bool ok = (int32_t)ctx.gpr[3] == CELL_OK;
    if (ok != expect_success) {
        fprintf(stderr, "FAIL open flags=%X returned %08X\n", flags, (uint32_t)ctx.gpr[3]);
        exit(1);
    }
    if (!ok) return nullptr;
    unsigned fd = 0;
    for (int i = 0; i < 4; ++i) fd = (fd << 8) | test_memory[256 + i];
    FILE* f = g_files[fd];
    g_files[fd] = nullptr;
    return f;
}

static void require(bool ok, const char* message)
{
    if (!ok) { fprintf(stderr, "FAIL %s\n", message); exit(1); }
}

static uint32_t allocate_guest(uint64_t size)
{
    ppu_context ctx{};
    ctx.gpr[3] = 128;
    ctx.gpr[4] = size;
    cellFsAllocateFileAreaWithoutZeroFill(&ctx);
    return (uint32_t)ctx.gpr[3];
}

int main(int argc, char** argv)
{
    require(argc == 2, "supply an isolated test directory");
    std::filesystem::create_directories(argv[1]);
    _putenv_s("PS3_HDD1_ROOT", argv[1]);
    strcpy((char*)test_memory + 128, "/dev_hdd1/highlights.sav");
    std::filesystem::path path = std::filesystem::path(argv[1]) / "highlights.sav";
    require(!std::filesystem::exists(path), "test file must not already exist");

    // Raw guest values deliberately avoid using the implementation's macros.
    open_guest(0x2, false);  // read/write alone must not create
    require(allocate_guest(16) == 0x80010006u, "allocation fails for a missing file");
    require(!std::filesystem::exists(path), "allocation must not create a missing file");
    FILE* f = open_guest(0x42);  // NHL's exact create request
    require(fwrite("goal", 1, 4, f) == 4, "write newly created highlight file");
    fclose(f);
    require(std::filesystem::file_size(path) == 4, "create wrote four bytes");

    f = open_guest(0x42);  // create again must preserve contents
    char content[8]{};
    require(fread(content, 1, 4, f) == 4 && !memcmp(content, "goal", 4), "create preserves existing data");
    fclose(f);

    require(allocate_guest(0x0C800000) == 0, "NHL's 200 MiB allocation succeeds");
    require(std::filesystem::file_size(path) == 0x0C800000, "allocation changes the logical size");
    f = open_guest(0x2);
    require(fread(content, 1, 4, f) == 4 && !memcmp(content, "goal", 4), "allocation preserves data");
    fclose(f);
    require(allocate_guest(4) == 0 && std::filesystem::file_size(path) == 4, "allocation can shrink");
    require(allocate_guest(UINT64_MAX) == 0x80010002u, "reject an unrepresentable size");

    f = open_guest(0x402);  // append + read/write, no create or truncate
    require(fseek(f, 0, SEEK_SET) == 0, "seek before append");
    require(fwrite("!", 1, 1, f) == 1, "append write");
    fclose(f);
    require(std::filesystem::file_size(path) == 5, "append did not truncate or overwrite");

    f = open_guest(0x202);  // truncate + read/write
    fclose(f);
    require(std::filesystem::file_size(path) == 0, "truncate emptied file");
    std::filesystem::remove(path);

    // Keep an existing cache under the installation's historical host layout.
    auto cache_dir = std::filesystem::path(argv[1]) / "cache" / "BLUS31540";
    std::filesystem::create_directories(cache_dir);
    auto cached_path = cache_dir / "highlights.sav";
    f = fopen(cached_path.string().c_str(), "wb");
    require(f != nullptr, "create cache fixture");
    require(fwrite("shot", 1, 4, f) == 4, "write cache fixture");
    fclose(f);
    strcpy((char*)test_memory + 1024, "BLUS31540");
    require(cellSysCacheMount((char*)(uintptr_t)1024) == 1, "reuse existing cache");
    require(!strcmp((char*)test_memory + 1056, "/dev_hdd1"), "mount returns the virtual root");
    f = open_guest(0x2);
    require(fread(content, 1, 4, f) == 4 && !memcmp(content, "shot", 4), "root open reaches existing cache");
    fclose(f);
    require(allocate_guest(0x0C800000) == 0, "allocation uses mounted cache");
    require(std::filesystem::file_size(cached_path) == 0x0C800000, "mounted allocation reaches same file");
    require(!std::filesystem::exists(path), "root open did not create a second highlight file");
    strcpy((char*)test_memory + 128, "/dev_hdd1/cache/BLUS31540/highlights.sav");
    f = open_guest(0x2);
    require(fread(content, 1, 4, f) == 4 && !memcmp(content, "shot", 4), "legacy cache path resolves to same data");
    fclose(f);
    std::filesystem::remove(cached_path);
    char host[2048];
    require(ps3_syscache_translate_path("/dev_hdd1", host, sizeof host) != 0 &&
            std::filesystem::path(host) == cache_dir, "bare root resolves to cache directory");
    require(!ps3_syscache_translate_path("/dev_hdd10/highlights.sav", host, sizeof host), "mount prefix has a boundary");
    strcpy((char*)test_memory + 1024, "FRESHREPLAY");
    require(cellSysCacheMount((char*)(uintptr_t)1024) == 0, "fresh mount reports cleared");
    require(std::filesystem::is_directory(std::filesystem::path(argv[1]) / "cache" / "FRESHREPLAY"), "fresh mount creates its directory");
    puts("PASS: guest open, allocation and real SysCache mount share one cache file");
}
