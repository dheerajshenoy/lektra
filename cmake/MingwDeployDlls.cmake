# Copies every non-system DLL that EXE (and the plugin DLLs already in DEST)
# needs into DEST, following imports recursively with objdump.
#
#   cmake -DEXE=<lektra.exe> -DDEST=<dir> -DOBJDUMP=<objdump>
#         "-DSEARCH_DIRS=<dir,dir>" -P MingwDeployDlls.cmake
#
# DLLs not found in SEARCH_DIRS (kernel32, user32, ...) are Windows system
# libraries and are left alone.

string(REPLACE "," ";" SEARCH_DIRS "${SEARCH_DIRS}")

set(_queue "${EXE}")
file(GLOB_RECURSE _plugins "${DEST}/*.dll")
list(APPEND _queue ${_plugins})

set(_seen "")
while(_queue)
    list(POP_FRONT _queue _file)
    execute_process(COMMAND "${OBJDUMP}" -p "${_file}"
        OUTPUT_VARIABLE _out RESULT_VARIABLE _rc ERROR_QUIET)
    if(NOT _rc EQUAL 0)
        continue()
    endif()

    string(REGEX MATCHALL "DLL Name: [^\r\n]+" _deps "${_out}")
    foreach(_dep IN LISTS _deps)
        string(REPLACE "DLL Name: " "" _name "${_dep}")
        string(STRIP "${_name}" _name)
        string(TOLOWER "${_name}" _key)
        if(_key IN_LIST _seen)
            continue()
        endif()
        list(APPEND _seen "${_key}")

        set(_src "")
        foreach(_dir IN LISTS SEARCH_DIRS)
            if(EXISTS "${_dir}/${_name}")
                set(_src "${_dir}/${_name}")
                break()
            endif()
        endforeach()
        if(NOT _src)
            continue()
        endif()

        get_filename_component(_real "${_src}" REALPATH)
        file(COPY_FILE "${_real}" "${DEST}/${_name}" ONLY_IF_DIFFERENT)
        list(APPEND _queue "${DEST}/${_name}")
    endforeach()
endwhile()

list(LENGTH _seen _n)
message(STATUS "MinGW deploy: scanned ${_n} imported DLL names into ${DEST}")
