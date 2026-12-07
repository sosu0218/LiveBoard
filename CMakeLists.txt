# LiveBoard — CMakeLists.txt
# 対象: Beat Saber 1.40.8_7379 / Quest (Android, arm64) / C++20
# 成果物: libliveboard.so
#
# HelloSos との違い: フック (beatsaber-hook) とゲームの部品の設計図
# (bs-cordl) を使うので、依存の CMake を extern/cmake.cmake から取り込む。
# HelloSos で paper2/fmt が壊れたのは紙ログ (paper2) を巻き込んだせいで、
# 今回は paper2 を入れていない (ログは Android 標準の logcat に直接出す)。
# もし初回ビルドでヘッダーが見つからなければ、ログを見て直すこと。

cmake_minimum_required(VERSION 3.21)
project(liveboard)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED MOD_ID)
    set(MOD_ID "liveboard")
endif()
if(NOT DEFINED MOD_VERSION)
    set(MOD_VERSION "0.1.0")
endif()

add_library(liveboard SHARED
    src/main.cpp
)

target_include_directories(liveboard PRIVATE
    include
    ${CMAKE_CURRENT_SOURCE_DIR}/extern/includes
)

# 依存 (beatsaber-hook / bs-cordl / scotland2 / fmt など) の設定を取り込む。
# qpm restore がプロジェクト直下に作る2ファイルが正解だった (2026-12-06 実機確認):
#   - qpm_defines.cmake: COMPILE_ID や EXTERN_DIR を決める (先に読む)
#   - extern.cmake: 全依存の include パス (fmt や bs-cordl/include 含む) と
#     extern/libs の .so 全部のリンクを設定する
# extern/cmake.cmake というファイルは存在しないので、以前の書き方では
# fmt/base.h が見つからずビルドが落ちていた。
include(${CMAKE_CURRENT_SOURCE_DIR}/qpm_defines.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/extern.cmake)

# beatsaber-hook のフックは、土台の関数 (A64HookFunction など) の実物が
# libbeatsaber-hook.so に入っていないので、公式テンプレートと同じく
# beatsaber-hook の shared/inline-hook のソースを自前で一緒に組み立てる。
RECURSE_FILES(src_inline_hook_c ${EXTERN_DIR}/includes/beatsaber-hook/shared/inline-hook/*.c)
RECURSE_FILES(src_inline_hook_cpp ${EXTERN_DIR}/includes/beatsaber-hook/shared/inline-hook/*.cpp)
target_sources(liveboard PRIVATE ${src_inline_hook_c} ${src_inline_hook_cpp})

# qpm_defines.cmake が MOD_ID を "LiveBoard" (名前由来) に上書きするので、
# mod の id はここで小文字に固定し直す。
# 名前は LB_ID / LB_VERSION にすること: ID というマクロ名は fmt のヘッダー内の
# テンプレート引数名と衝突して、fmt が壊れる (2026-12-06 実機確認)。
target_compile_definitions(liveboard PRIVATE
    LB_ID="liveboard"
    LB_VERSION="0.1.13"
)

# Android 標準のログ (logcat) 用ライブラリだけリンクする。
target_link_libraries(liveboard PRIVATE log)

# extern.cmake は extern/libs の .so を全部リンクする (debug 版も含む)。
# 実機に無い debug 版への依存が .so に残ると、mod 自体が読み込まれなくなるので、
# 実際に使っているものだけ依存に残す。
target_link_options(liveboard PRIVATE -Wl,--as-needed)

# 出力名を libliveboard.so にする (mod.json の modFiles と一致させる)。
set_target_properties(liveboard PROPERTIES
    OUTPUT_NAME "liveboard"
    PREFIX "lib"
    SUFFIX ".so"
)
