# Generates the AppVersion inventory table declared in
# crosspad/app/AppVersions.hpp — the build-time record of which app submodules
# went into this binary, at which commit, against which manifest pin.
#
# Shared by every CMake-based platform (ESP-IDF firmware, PC simulator) so the
# two report the same thing in the same order. PlatformIO has its own generator
# emitting the same table from Python.
#
#   crosspad_generate_app_versions(
#       OUTPUT   <path to generated .cpp>
#       APPS     <dirs>       # app component/submodule dirs (registry ids)
#       SHARED   <dirs>       # crosspad-core, crosspad-gui, ...
#       MANIFEST <apps.json>  # optional; supplies the recorded ref per app id
#       JSON     <path>       # optional; also writes {"apps": {"<appId>": "<version>"}}
#   )
#
# An entry's version is `git describe --tags --always` of its directory with a
# leading 'v' dropped ("0.24.3", "0.24.3-5-g3a9c689", a bare "791aef0" for an
# untagged repo); "" when git fails or the directory is not its own repo.

set(CROSSPAD_APP_VERSIONS_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(_crosspad_manifest_ref out_var manifest_text app_id)
    set(${out_var} "" PARENT_SCOPE)
    if(manifest_text STREQUAL "" OR CMAKE_VERSION VERSION_LESS 3.19)
        return()
    endif()
    string(JSON _installed ERROR_VARIABLE _err GET "${manifest_text}" "installed")
    if(_err)
        return()
    endif()
    string(JSON _entry ERROR_VARIABLE _err GET "${_installed}" "${app_id}")
    if(_err)
        return()
    endif()
    string(JSON _ref ERROR_VARIABLE _err GET "${_entry}" "ref")
    if(NOT _err)
        set(${out_var} "${_ref}" PARENT_SCOPE)
    endif()
endfunction()

function(_crosspad_appver_entry out_var out_version dir app_id manifest_text)
    set(_commit "unknown")
    set(_ref "")
    set(_dirty "false")
    set(_version "")

    execute_process(COMMAND git rev-parse --short HEAD
                    WORKING_DIRECTORY "${dir}"
                    OUTPUT_VARIABLE _out OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _res)
    if(_res EQUAL 0 AND _out)
        set(_commit "${_out}")
    endif()

    execute_process(COMMAND git rev-parse --abbrev-ref HEAD
                    WORKING_DIRECTORY "${dir}"
                    OUTPUT_VARIABLE _branch OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _res)
    if(_res EQUAL 0 AND _branch AND NOT _branch STREQUAL "HEAD")
        set(_ref "${_branch}")
    endif()

    # The manifest pin wins over the checked-out branch: it is what the project
    # asked for, and a divergence between the two is exactly what a reader of
    # this telemetry wants to see.
    if(NOT app_id STREQUAL "")
        _crosspad_manifest_ref(_pin "${manifest_text}" "${app_id}")
        if(NOT _pin STREQUAL "")
            set(_ref "${_pin}")
        endif()
    endif()

    execute_process(COMMAND git status --porcelain
                    WORKING_DIRECTORY "${dir}"
                    OUTPUT_VARIABLE _status OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _res)
    if(_res EQUAL 0 AND NOT _status STREQUAL "")
        set(_dirty "true")
    endif()

    # A directory that is not its own repository (an app kept in-tree rather
    # than as a submodule) resolves to the PARENT repo's commit. Say so, or the
    # reader compares that hash against the app repo and sees noise.
    # The same goes for its version: a parent's tag is not the app's.
    if(NOT EXISTS "${dir}/.git")
        set(_ref "in-tree")
    else()
        execute_process(COMMAND git describe --tags --always
                        WORKING_DIRECTORY "${dir}"
                        OUTPUT_VARIABLE _out OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET RESULT_VARIABLE _res)
        if(_res EQUAL 0 AND _out MATCHES "^[0-9A-Za-z._+-]+$")
            string(REGEX REPLACE "^v" "" _version "${_out}")
        endif()
    endif()

    get_filename_component(_name "${dir}" NAME)
    set(${out_var}
        "    { \"${_name}\", \"${app_id}\", \"${_commit}\", \"${_ref}\", ${_dirty}, \"${_version}\" },\n"
        PARENT_SCOPE)
    set(${out_version} "${_version}" PARENT_SCOPE)
endfunction()

function(crosspad_generate_app_versions)
    cmake_parse_arguments(CAV "" "OUTPUT;MANIFEST;JSON" "APPS;SHARED" ${ARGN})
    if(NOT CAV_OUTPUT)
        message(FATAL_ERROR "crosspad_generate_app_versions: OUTPUT is required")
    endif()

    set(_manifest "")
    if(CAV_MANIFEST AND EXISTS "${CAV_MANIFEST}")
        file(READ "${CAV_MANIFEST}" _manifest)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     "${CAV_MANIFEST}")
    endif()

    set(_APPVER_ENTRIES "")
    set(_json_apps "")
    foreach(_dir ${CAV_SHARED})
        if(IS_DIRECTORY "${_dir}")
            _crosspad_appver_entry(_entry _ver "${_dir}" "" "${_manifest}")
            string(APPEND _APPVER_ENTRIES "${_entry}")
        endif()
    endforeach()
    foreach(_dir ${CAV_APPS})
        if(NOT IS_DIRECTORY "${_dir}")
            continue()
        endif()
        get_filename_component(_name "${_dir}" NAME)
        string(REGEX REPLACE "^crosspad-" "" _app_id "${_name}")
        _crosspad_appver_entry(_entry _ver "${_dir}" "${_app_id}" "${_manifest}")
        string(APPEND _APPVER_ENTRIES "${_entry}")
        if(NOT _app_id STREQUAL "" AND NOT _ver STREQUAL "")
            if(NOT _json_apps STREQUAL "")
                string(APPEND _json_apps ",")
            endif()
            string(APPEND _json_apps "\n    \"${_app_id}\": \"${_ver}\"")
        endif()
    endforeach()

    # The same versions for the packaging tools (tools/make_fw_package.py):
    # {"apps": {"<appId>": "<version>"}}, rewritten only when it changes.
    if(CAV_JSON)
        if(_json_apps STREQUAL "")
            set(_json "{\n  \"apps\": {}\n}\n")
        else()
            set(_json "{\n  \"apps\": {${_json_apps}\n  }\n}\n")
        endif()
        set(_old "")
        if(EXISTS "${CAV_JSON}")
            file(READ "${CAV_JSON}" _old)
        endif()
        if(NOT _old STREQUAL _json)
            file(WRITE "${CAV_JSON}" "${_json}")
        endif()
    endif()

    # Re-run configure when a submodule moves, otherwise the baked-in inventory
    # keeps describing whatever was checked out the day the build dir was made.
    foreach(_dir ${CAV_SHARED} ${CAV_APPS})
        set(_head "")
        if(IS_DIRECTORY "${_dir}/.git")
            set(_head "${_dir}/.git/HEAD")
        elseif(EXISTS "${_dir}/.git")
            # Submodule: .git is a file pointing at the real gitdir, and its own
            # mtime never moves on checkout — depend on the HEAD it points to.
            file(READ "${_dir}/.git" _gitdir_line)
            string(REGEX REPLACE "^gitdir:[ \t]*([^\r\n]*).*$" "\\1"
                   _gitdir "${_gitdir_line}")
            string(STRIP "${_gitdir}" _gitdir)
            if(NOT IS_ABSOLUTE "${_gitdir}")
                set(_gitdir "${_dir}/${_gitdir}")
            endif()
            set(_head "${_gitdir}/HEAD")
        endif()
        if(_head AND EXISTS "${_head}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                         "${_head}")
        endif()
    endforeach()

    configure_file("${CROSSPAD_APP_VERSIONS_DIR}/app_versions.cpp.in"
                   "${CAV_OUTPUT}" @ONLY)
endfunction()
