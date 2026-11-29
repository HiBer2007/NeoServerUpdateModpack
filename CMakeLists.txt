cmake_minimum_required(VERSION 3.20)

# ============================================================
# 双版本号（用户裁定 2026-11-17）：
#   外部发布版本 = version.json 的 external（x.x.x，仅「发布一版」时递增）
#   内部构建版本 = version.json 的 internal（x.x.x，日常迭代只递增它）
#   完整版本     = external.internal（x.x.x.x.x.x，6 段）
#   递增工具：tools/bump_version.ps1（-Part external-patch / internal-patch ...）
#   Git 提交（短哈希，含 -dirty）单独记录，用于定位构建。
# ============================================================
set(NSUM_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/version.json")
if(NOT EXISTS "${NSUM_VERSION_FILE}")
    message(FATAL_ERROR "version.json not found at ${NSUM_VERSION_FILE}")
endif()
file(READ "${NSUM_VERSION_FILE}" _nsum_version_json)
string(JSON NSUM_EXTERNAL_VERSION GET "${_nsum_version_json}" external)
string(JSON NSUM_INTERNAL_VERSION GET "${_nsum_version_json}" internal)
if(NOT NSUM_EXTERNAL_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "version.json external must be x.x.x (got '${NSUM_EXTERNAL_VERSION}')")
endif()
if(NOT NSUM_INTERNAL_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "version.json internal must be x.x.x (got '${NSUM_INTERNAL_VERSION}')")
endif()
set(NSUM_FULL_VERSION "${NSUM_EXTERNAL_VERSION}.${NSUM_INTERNAL_VERSION}")

project(NeoServerUpdateModpack VERSION ${NSUM_EXTERNAL_VERSION} LANGUAGES CXX)

option(NSUM_LINUX_CLI "Build headless Linux CLI runtime (no GUI, no installer)" OFF)

if(NOT WIN32)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_options("SHELL:-D__declspec(x)=")
endif()

set(NSUM_GIT_COMMIT "unknown")
set(NSUM_GIT_DIRTY "")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _nsum_commit OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET RESULT_VARIABLE _nsum_commit_rc)
    execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _nsum_status OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    if(_nsum_commit_rc EQUAL 0 AND _nsum_commit)
        set(NSUM_GIT_COMMIT "${_nsum_commit}")
    endif()
    if(NOT _nsum_status STREQUAL "")
        set(NSUM_GIT_DIRTY "-dirty")
    endif()
endif()
set(NSUM_GIT_COMMIT_FULL "${NSUM_GIT_COMMIT}${NSUM_GIT_DIRTY}")

add_compile_definitions(
    NSUM_EXTERNAL_VERSION="${NSUM_EXTERNAL_VERSION}"
    NSUM_INTERNAL_VERSION="${NSUM_INTERNAL_VERSION}"
    NSUM_FULL_VERSION="${NSUM_FULL_VERSION}"
    NSUM_GIT_COMMIT="${NSUM_GIT_COMMIT_FULL}"
)
message(STATUS "NSUM version: external=${NSUM_EXTERNAL_VERSION} internal=${NSUM_INTERNAL_VERSION} full=${NSUM_FULL_VERSION} git=${NSUM_GIT_COMMIT_FULL}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(WIN32 AND NOT DEFINED CMAKE_RC_COMPILER)
    find_program(WIN_RC_COMPILER NAMES rc
        PATHS "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
              "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64"
        NO_DEFAULT_PATH
    )
    if(WIN_RC_COMPILER)
        set(CMAKE_RC_COMPILER "${WIN_RC_COMPILER}" CACHE FILEPATH "Resource Compiler")
    endif()
endif()

# ============================================================
# 版本资源: 为 EXE/DLL 写入 VERSIONINFO (描述、版本、产品名等)
# 用法: nsum_add_version_info(<target> "<FileDescription>" "<ProductName>")
# ============================================================
set(NSUM_VERSION_TEMPLATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/version.rc.in")

function(nsum_add_version_info target desc product)
    if(NOT WIN32)
        return()
    endif()
    if(NOT TARGET ${target})
        return()
    endif()
    get_target_property(_nsum_type ${target} TYPE)
    if(_nsum_type STREQUAL "EXECUTABLE")
        set(_nsum_filetype "VFT_APP")
        set(_nsum_original "${target}.exe")
    else()
        set(_nsum_filetype "VFT_DLL")
        set(_nsum_original "${target}.dll")
    endif()

    set(_nsum_icon_block "")
    if(ARGC GREATER 3)
        set(_nsum_icon "${ARGV3}")
        if(EXISTS "${_nsum_icon}")
            set(_nsum_icon_block "IDI_ICON1 ICON \"${_nsum_icon}\"")
        endif()
    endif()

    set(_nsum_rc "${CMAKE_CURRENT_BINARY_DIR}/version_${target}.rc")
    file(READ "${NSUM_VERSION_TEMPLATE}" _nsum_content)
    string(REPLACE "@NSUM_VER_MAJOR@" "${PROJECT_VERSION_MAJOR}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_VER_MINOR@" "${PROJECT_VERSION_MINOR}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_VER_PATCH@" "${PROJECT_VERSION_PATCH}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_VER_BUILD@" "0" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_VERSION@" "${NSUM_EXTERNAL_VERSION}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_BUILD_VERSION@" "${NSUM_FULL_VERSION}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_INTERNAL_VERSION_ONLY@" "${NSUM_INTERNAL_VERSION}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_GIT_COMMIT@" "${NSUM_GIT_COMMIT_FULL}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_DESC@" "${desc}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_PRODUCT@" "${product}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_INTERNAL@" "${target}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_ORIGINAL@" "${_nsum_original}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_FILETYPE@" "${_nsum_filetype}" _nsum_content "${_nsum_content}")
    string(REPLACE "@NSUM_ICON_BLOCK@" "${_nsum_icon_block}" _nsum_content "${_nsum_content}")
    set(_nsum_utf8bom "")
    string(ASCII 239 187 191 _nsum_utf8bom)
    file(WRITE "${_nsum_rc}" "${_nsum_utf8bom}${_nsum_content}")
    target_sources(${target} PRIVATE "${_nsum_rc}")
endfunction()

set(NBTCPP_BUILD_EXAMPLES OFF)
add_subdirectory(nbtcpp EXCLUDE_FROM_ALL)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Core)

if(NOT DEFINED INSTALLER_ONLY_BUILD)
    find_package(nlohmann_json REQUIRED)
    find_package(yaml-cpp REQUIRED)
    find_package(tomlplusplus REQUIRED)
    find_package(spdlog REQUIRED)
    find_package(libzippp REQUIRED)
endif()

# ============================================================
# HiBerCommonInstaller 独立构建（installer-static 预设）：
# 整包安装器 = hci_gui（静态 Qt）+ HCI_PRODUCT_FILES 内嵌
# product/flows/deploy（单文件分发，替代旧 modules/NeoInstaller）
# ============================================================
if(INSTALLER_ONLY_BUILD)
    find_package(nlohmann_json CONFIG REQUIRED)
    find_package(Lua REQUIRED)
    find_package(ZLIB REQUIRED)
    find_package(libzippp CONFIG REQUIRED)
    find_package(cpr CONFIG REQUIRED)

    # NSUM 特化安装器版本（单点定义；产物名/版本资源/--version 全部依赖它）
    set(NSUM_INSTALLER_VERSION "1.0.0")
    set(HCI_VERSION "${NSUM_INSTALLER_VERSION}")
    set(HCI_GUI_OUTPUT_NAME "NSUM_Installer_${NSUM_INSTALLER_VERSION}")

    set(HCI_BUILD_GUI ON)
    # CLI 壳：供 bridge 以 --cli --json 驱动安装并回显进度（默认关，-DHCI_BUILD_CLI=ON 打开）
    if(NOT DEFINED HCI_BUILD_CLI)
        set(HCI_BUILD_CLI OFF)
    endif()
    set(HCI_BUILD_TUI OFF)
    set(HCI_BUILD_EXAMPLES OFF)
    set(HIBERGUI_BUILD_EXAMPLES OFF)

    if(NOT DEFINED DEPLOY_SOURCE)
        set(DEPLOY_SOURCE "${CMAKE_SOURCE_DIR}/build/deploy")
    endif()

    # 内嵌 payload：整个 build/deploy（跳过 .dmp 与 config/custom，沿旧规则）
    # + nsum_installer/ 的 product.json（版本经 configure_file 注入）/ flows / LICENSE
    set(NSI_ROOT "${CMAKE_SOURCE_DIR}/nsum_installer")
    set(NSI_GENERATED "${CMAKE_BINARY_DIR}/nsum_generated")
    file(MAKE_DIRECTORY "${NSI_GENERATED}")
    configure_file("${NSI_ROOT}/product.json" "${NSI_GENERATED}/product.json" @ONLY)

    set(HCI_PRODUCT_FILES "")
    if(EXISTS "${DEPLOY_SOURCE}")
        file(GLOB_RECURSE _deploy_files LIST_DIRECTORIES false "${DEPLOY_SOURCE}/*")
        foreach(_f IN LISTS _deploy_files)
            file(RELATIVE_PATH _rel "${DEPLOY_SOURCE}" "${_f}")
            string(REPLACE "\\" "/" _rel "${_rel}")
            if(_rel MATCHES ".*\\.dmp$" OR _rel MATCHES "^config/custom/")
                continue()
            endif()
            list(APPEND HCI_PRODUCT_FILES "deploy/${_rel}=${_f}")
        endforeach()
    endif()
    list(APPEND HCI_PRODUCT_FILES "product.json=${NSI_GENERATED}/product.json")
    foreach(_f install.json uninstall.json repair.json upgrade.json LICENSE.txt)
        if(EXISTS "${NSI_ROOT}/${_f}")
            list(APPEND HCI_PRODUCT_FILES "${_f}=${NSI_ROOT}/${_f}")
        endif()
    endforeach()
    message(STATUS "NSUM installer: embedding ${HCI_PRODUCT_FILES}")

    add_subdirectory(modules/HiBerCommonInstaller)

    # NSUM 专属参数/步骤拓展（--with-editor 等）：静态链接并入 hci_gui
    # （HCI_REGISTER_EXTENSION 静态注册，不再使用 DLL 放置方式）
    target_sources(hci_gui PRIVATE
        "${NSI_ROOT}/ext/nsum_args_ext.cpp"
        "${CMAKE_SOURCE_DIR}/modules/HiBerCommonInstaller/ext/git/src/git_ext.cpp"
        "${CMAKE_SOURCE_DIR}/modules/HiBerCommonInstaller/ext/winget/src/winget_ext.cpp"
    )

    # CLI 版同样需要 git 步骤（bridge 无人值守安装 Runtime 时用 hci_cli）：
    # 否则 install.json 里的 git_plan / git_finalize 会报 unknown step type。
    target_sources(hci_cli PRIVATE
        "${CMAKE_SOURCE_DIR}/modules/HiBerCommonInstaller/ext/git/src/git_ext.cpp"
        "${CMAKE_SOURCE_DIR}/modules/HiBerCommonInstaller/ext/winget/src/winget_ext.cpp"
    )

    # CLI 分发目录（供 bridge 以 --cli --json 无人值守装 Runtime）：
    # hci_cli.exe + product.json + install.json（无快捷方式）+ LICENSE.txt + deploy/
    add_custom_target(hci_cli_dist ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/nsum_cli_dist"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:hci_cli>" "${CMAKE_BINARY_DIR}/nsum_cli_dist/hci_cli.exe"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NSI_GENERATED}/product.json" "${CMAKE_BINARY_DIR}/nsum_cli_dist/product.json"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NSI_ROOT}/install_cli.json" "${CMAKE_BINARY_DIR}/nsum_cli_dist/install.json"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NSI_ROOT}/LICENSE.txt" "${CMAKE_BINARY_DIR}/nsum_cli_dist/LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -P "${NSI_ROOT}/release_cli_dist.cmake" "${DEPLOY_SOURCE}" "${CMAKE_BINARY_DIR}/nsum_cli_dist/deploy"
        DEPENDS hci_cli
        COMMENT "Assemble NSUM CLI runtime installer dist (nsum_cli_dist)")
    # 便捷释放：hci_gui.exe（含运行时 DLL，过滤中间产物）复制到构建目录根
    # （build_nsum_installer/），方便直接查找/运行
    add_custom_target(hci_gui_release_to_root ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}"
        COMMAND ${CMAKE_COMMAND} -P "${NSI_ROOT}/release_hci_gui.cmake"
                "$<TARGET_FILE_DIR:hci_gui>" "${CMAKE_BINARY_DIR}"
        DEPENDS hci_gui
        COMMENT "Release hci_gui.exe (+ runtime DLLs) to ${CMAKE_BINARY_DIR} root"
    )
endif()

if(NOT DEFINED INSTALLER_ONLY_BUILD)
# ============================================================
# Shared Libraries (引擎核心，静态库)
# ============================================================
add_subdirectory(modules/CommonLoggerCPP)
if(NOT NSUM_LINUX_CLI)
    add_subdirectory(modules/HiBerGUILibCPP)
    add_subdirectory(modules/GitIgnoreMarkup)
    add_subdirectory(modules/CrashTrackerHandleLib)
    add_subdirectory(modules/PowerHelper)
endif()
add_subdirectory(modules/NeoCore)
add_subdirectory(modules/NeoWorkspace)
add_subdirectory(modules/NeoBuild)

# ============================================================
# Plugin DLLs — Config Parsers (运行时加载)
# ============================================================
add_subdirectory(modules/NeoParser_JSON)
add_subdirectory(modules/NeoParser_YAML)
add_subdirectory(modules/NeoParser_TOML)
add_subdirectory(modules/NeoParser_SNBT)
add_subdirectory(modules/NeoParser_TXT)
add_subdirectory(modules/NeoParser_Properties)

# ============================================================
# Plugin DLLs — Pointer Resolvers (运行时加载)
# ============================================================
add_subdirectory(modules/NeoPointer_Modrinth)
add_subdirectory(modules/NeoPointer_DirectURL)

# ============================================================
# Plugin DLLs — Exporters (运行时加载)
# ============================================================
add_subdirectory(modules/NeoExporter_MCBBS)
add_subdirectory(modules/NeoExporter_Modrinth)
add_subdirectory(modules/NeoExporter_HMCL)
add_subdirectory(modules/NeoExporter_NSUM)

if(NOT NSUM_LINUX_CLI)
# ============================================================
# Editor Extensions DLLs (编辑器扩展，运行时加载)
# ============================================================
add_subdirectory(modules/NeoEditorExtension_Pointer_Modrinth)
add_subdirectory(modules/NeoEditorExtension_Pointer_DirectURL)
add_subdirectory(modules/NeoEditorExtension_Parser_JSON)
add_subdirectory(modules/NeoEditorExtension_Parser_YAML)
add_subdirectory(modules/NeoEditorExtension_Parser_TOML)
add_subdirectory(modules/NeoEditorExtension_Parser_SNBT)
add_subdirectory(modules/NeoEditorExtension_Parser_TXT)
add_subdirectory(modules/NeoEditorExtension_Parser_Properties)

# ============================================================
# GUI / CLI (静态链接共享库)
# ============================================================
add_subdirectory(modules/EditorDemo)
add_subdirectory(modules/GUIWorker)
add_subdirectory(modules/NeoCLI)

# ============================================================
# CrashTracker (崩溃分析工具)
# ============================================================
add_subdirectory(modules/CrashTracker)

# ============================================================
# Executables
# ============================================================
add_subdirectory(modules/NeoWorkspaceEditor)
else()
add_subdirectory(modules/NeoCLI)
endif()
endif()

# ============================================================
# 主程序 (仅非 Installer 构建)
# ============================================================
if(NOT DEFINED INSTALLER_ONLY_BUILD)
if(WIN32)
    file(GLOB_RECURSE APP_SOURCES src/main.cpp resources/app.rc)
else()
    file(GLOB_RECURSE APP_SOURCES src/main_linux.cpp)
endif()
add_executable(${PROJECT_NAME} ${APP_SOURCES})
target_include_directories(${PROJECT_NAME}
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if(WIN32)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE NeoCore NeoWorkspace NeoBuild NeoCLI GUIWorker HiBerGUILibrary CrashTrackerHandleLib
        PRIVATE libzippp::libzippp
        PRIVATE ${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows/debug/lib/zip.lib
    )
else()
    target_link_libraries(${PROJECT_NAME}
        PRIVATE NeoCore NeoWorkspace NeoBuild NeoCLI
        PRIVATE libzippp::libzippp
    )
    set_target_properties(${PROJECT_NAME} PROPERTIES
        BUILD_RPATH "\$ORIGIN/lib"
        INSTALL_RPATH "\$ORIGIN/lib")
endif()

nsum_add_version_info(${PROJECT_NAME}
    "NSUM 构建工具 - 新服务器自动更新整合包控制器"
    "NSUM构建工具")

# ============================================================
# 插件目标列表
# ============================================================
set(PARSER_TARGETS
    NeoParser_JSON NeoParser_YAML NeoParser_TOML NeoParser_SNBT NeoParser_TXT
    NeoParser_Properties)
set(POINTER_TARGETS
    NeoPointer_Modrinth NeoPointer_DirectURL)
set(EXPORTER_TARGETS
    NeoExporter_MCBBS NeoExporter_Modrinth NeoExporter_HMCL NeoExporter_NSUM)

set(DEPLOY_DIR "${CMAKE_BINARY_DIR}/deploy")

# ============================================================
# 部署目标: 构建时始终执行，仅在依赖变更时复制文件
# ============================================================
if(NSUM_LINUX_CLI)
    set(DEPLOY_DEPS ${PROJECT_NAME} ${PARSER_TARGETS} ${POINTER_TARGETS} ${EXPORTER_TARGETS})
else()
    set(DEPLOY_DEPS ${PROJECT_NAME} NeoWorkspaceEditor CrashTracker PowerHelper
        ${PARSER_TARGETS} ${POINTER_TARGETS} ${EXPORTER_TARGETS})
endif()

add_custom_target(neo_deploy ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/parsers"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/pointers"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/exporters"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:${PROJECT_NAME}>" "${DEPLOY_DIR}/"
    COMMENT "Deploy: preparing deploy directory"
    DEPENDS ${DEPLOY_DEPS}
)

if(TARGET NeoWorkspaceEditor)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:NeoWorkspaceEditor>" "${DEPLOY_DIR}/"
        COMMENT "Deploy: NeoWorkspaceEditor.exe -> deploy/"
    )
endif()

if(TARGET CrashTracker)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:CrashTracker>" "${DEPLOY_DIR}/"
        COMMENT "Deploy: CrashTracker.exe -> deploy/"
    )
endif()

if(TARGET PowerHelper AND NOT POWERHELPER_STANDALONE_ONLY)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:PowerHelper>" "${DEPLOY_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:PowerHelperCore>" "${DEPLOY_DIR}/"
        COMMENT "Deploy: PowerHelper.exe + PowerHelperCore.dll -> deploy/"
    )
endif()

find_program(NSUM_PWSH NAMES pwsh powershell)
if(NSUM_PWSH)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND "${NSUM_PWSH}" -NoProfile -ExecutionPolicy Bypass -File
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_docs.ps1" -Profile with-editor
            -Out "${DEPLOY_DIR}/docs"
        COMMENT "Deploy: bilingual docs -> deploy/docs (Editor payload hidden in _editor/)"
    )
else()
    message(WARNING "pwsh/powershell not found: docs will not be deployed")
endif()

# windeployqt: 对 deploy 目录中的 EXE 执行 (Qt DLL 直接进入 deploy/)
if(WIN32)
    get_target_property(_qt_qmake Qt6::qmake IMPORTED_LOCATION)
    if(_qt_qmake)
        get_filename_component(_qt_bin_dir "${_qt_qmake}" DIRECTORY)
        find_program(WINDEPLOYQT NAMES windeployqt PATHS "${_qt_bin_dir}" NO_DEFAULT_PATH)
        if(WINDEPLOYQT)
            add_custom_command(TARGET neo_deploy POST_BUILD
                COMMAND "${WINDEPLOYQT}"
                    \"${DEPLOY_DIR}/${PROJECT_NAME}.exe\"
                    --no-translations --no-opengl-sw --no-compiler-runtime --no-system-d3d-compiler
                COMMENT "windeployqt -> deploy/"
            )
            if(TARGET NeoWorkspaceEditor)
                add_custom_command(TARGET neo_deploy POST_BUILD
                    COMMAND "${WINDEPLOYQT}"
                        \"${DEPLOY_DIR}/NeoWorkspaceEditor.exe\"
                        --no-translations --no-opengl-sw --no-compiler-runtime --no-system-d3d-compiler
                    COMMENT "windeployqt NeoWorkspaceEditor -> deploy/"
                )
            endif()
            if(TARGET PowerHelper AND NOT POWERHELPER_STANDALONE_ONLY)
                add_custom_command(TARGET neo_deploy POST_BUILD
                    COMMAND "${WINDEPLOYQT}"
                        \"${DEPLOY_DIR}/PowerHelper.exe\"
                        --no-translations --no-opengl-sw --no-compiler-runtime --no-system-d3d-compiler
                    COMMENT "windeployqt PowerHelper -> deploy/"
                )
            endif()
        endif()
    endif()
endif()

foreach(parser IN LISTS PARSER_TARGETS)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${parser}>" "${DEPLOY_DIR}/parsers/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/modules/${parser}/${parser}.meta.json"
            "${DEPLOY_DIR}/parsers/"
        COMMENT "Deploy: ${parser} -> deploy/parsers/"
    )
endforeach()

foreach(ptr IN LISTS POINTER_TARGETS)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${ptr}>" "${DEPLOY_DIR}/pointers/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/modules/${ptr}/${ptr}.meta.json"
            "${DEPLOY_DIR}/pointers/"
        COMMENT "Deploy: ${ptr} -> deploy/pointers/"
    )
endforeach()

foreach(exporter IN LISTS EXPORTER_TARGETS)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${exporter}>" "${DEPLOY_DIR}/exporters/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/modules/${exporter}/${exporter}.meta.json"
            "${DEPLOY_DIR}/exporters/"
        COMMENT "Deploy: ${exporter} -> deploy/exporters/"
    )
endforeach()

if(NOT NSUM_LINUX_CLI)
set(EDITOR_EXT_TARGETS
    NeoEditorExtension_Pointer_Modrinth
    NeoEditorExtension_Pointer_DirectURL)

add_custom_command(TARGET neo_deploy POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/editor/extension/pointer"
    COMMENT "Deploy: editor/extension/pointer/"
)
foreach(ext IN LISTS EDITOR_EXT_TARGETS)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${ext}>" "${DEPLOY_DIR}/editor/extension/pointer/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/modules/${ext}/${ext}.meta.json"
            "${DEPLOY_DIR}/editor/extension/pointer/"
        COMMENT "Deploy: ${ext} -> deploy/editor/extension/pointer/"
    )
endforeach()
endif()

if(NOT NSUM_LINUX_CLI)
set(PARSER_EDITOR_TARGETS
    NeoEditorExtension_Parser_JSON NeoEditorExtension_Parser_YAML
    NeoEditorExtension_Parser_TOML NeoEditorExtension_Parser_SNBT
    NeoEditorExtension_Parser_TXT NeoEditorExtension_Parser_Properties)

add_custom_command(TARGET neo_deploy POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_DIR}/editor/extension/parsers"
    COMMENT "Deploy: editor/extension/parsers/"
)
foreach(ext IN LISTS PARSER_EDITOR_TARGETS)
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${ext}>" "${DEPLOY_DIR}/editor/extension/parsers/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/modules/${ext}/${ext}.meta.json"
            "${DEPLOY_DIR}/editor/extension/parsers/"
        COMMENT "Deploy: ${ext} -> deploy/editor/extension/parsers/"
    )
endforeach()
endif()

# ============================================================
# 拷贝 vcpkg 运行时 DLL 到 deploy/ (构建时执行)
# ============================================================
if(WIN32)
    if(CMAKE_BUILD_TYPE MATCHES "Debug")
        set(VCPKG_RUNTIME_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows/debug/bin")
    else()
        set(VCPKG_RUNTIME_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows/bin")
    endif()
    add_custom_command(TARGET neo_deploy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -D SRC="${VCPKG_RUNTIME_DIR}" -D DST="${DEPLOY_DIR}" -P
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_runtime_dlls.cmake"
        COMMENT "Deploy: vcpkg runtime DLLs -> deploy/"
    )
endif()

# ============================================================
# 版本资源: 插件 DLL (VERSIONINFO)
# ============================================================
foreach(_t NeoParser_JSON NeoParser_YAML NeoParser_TOML NeoParser_SNBT NeoParser_TXT NeoParser_Properties)
    nsum_add_version_info(${_t} "NSUM 配置解析器插件 (${_t})" "NSUM构建工具")
endforeach()
foreach(_t NeoPointer_Modrinth NeoPointer_DirectURL)
    nsum_add_version_info(${_t} "NSUM 指针解析器插件 (${_t})" "NSUM构建工具")
endforeach()
foreach(_t NeoExporter_MCBBS NeoExporter_Modrinth NeoExporter_HMCL NeoExporter_NSUM)
    nsum_add_version_info(${_t} "NSUM 导出插件 (${_t})" "NSUM构建工具")
endforeach()
foreach(_t NeoEditorExtension_Pointer_Modrinth NeoEditorExtension_Pointer_DirectURL)
    nsum_add_version_info(${_t} "NSUM 指针编辑器扩展 (${_t})" "NSUM构建工具")
endforeach()
foreach(_t NeoEditorExtension_Parser_JSON NeoEditorExtension_Parser_YAML
       NeoEditorExtension_Parser_TOML NeoEditorExtension_Parser_SNBT
       NeoEditorExtension_Parser_TXT NeoEditorExtension_Parser_Properties)
    nsum_add_version_info(${_t} "NSUM 配置编辑器扩展 (${_t})" "NSUM构建工具")
endforeach()

endif() # INSTALLER_ONLY_BUILD
