"""#414: CMake takes the lifted PPU code from recompiled_opt (written by nhl_ppu_opt.py) unless NHL_PPU_OPT=OFF.
usage: nhl_e414.py <port dir>"""
import sys, os, shutil, glob
P = sys.argv[1].rstrip('\\/'); B = P + r'\runs\before_414'; os.makedirs(B, exist_ok=True)
f = P + r'\nhl\port\CMakeLists.txt'; t = open(f, encoding='utf-8', newline='').read()
if 'NHL_PPU_OPT' in t: print('present'); sys.exit()
shutil.copy2(f, B); nl = '\r\n' if '\r\n' in t[:2000] else '\n'; t = t.replace('\r\n', '\n')
a = '    "${RECOMP_DIR}/*.c"\n    "${RECOMP_DIR}/*.cpp"\n)\n'; assert t.count(a) == 1
t = t.replace(a, a + '''# [#414] tools/nhl_ppu_opt.py's copies: guest registers as C locals. Run it after every change to the lifted sources.
option(NHL_PPU_OPT "Build recompiled_opt instead of recompiled" ON)
set(NHL_T32_FUNCS nhl_t32_funcs.cpp)
if(NHL_PPU_OPT)
    list(LENGTH RECOMP_SOURCES _n_orig)
    file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS "${RECOMP_DIR}_opt/ppu_recomp*.cpp")
    list(LENGTH RECOMP_SOURCES _n_opt)
    if(NOT _n_orig EQUAL _n_opt)
        message(FATAL_ERROR "recompiled_opt has ${_n_opt} files, recompiled ${_n_orig}: run tools/nhl_ppu_opt.py")
    endif()
    set(NHL_T32_FUNCS "${RECOMP_DIR}_opt/nhl_t32_funcs.cpp")
endif()
''')
n = t.count('nhl_t32_funcs.cpp'); head, tail = t.split('set(NHL_T32_FUNCS "${RECOMP_DIR}_opt/nhl_t32_funcs.cpp")', 1)
print('uses of nhl_t32_funcs.cpp:', tail.count('nhl_t32_funcs.cpp')); tail = tail.replace('nhl_t32_funcs.cpp', '${NHL_T32_FUNCS}')
t = head + 'set(NHL_T32_FUNCS "${RECOMP_DIR}_opt/nhl_t32_funcs.cpp")' + tail
open(f, 'w', encoding='utf-8', newline='').write(t.replace('\n', nl)); print('done')
