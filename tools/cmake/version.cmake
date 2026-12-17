# Writes prism_version.h (src/version.cpp, src/application.rc) at each build: the version from project() (major.minor.patch)
# and the commit, marked when the tree has changes not committed.
# configure_file rewrites the header only when its text changes, so an unchanged build recompiles nothing.
find_package(Git QUIET)
set(PRISM_COMMIT "unknown")
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE failed ERROR_QUIET)
    if(NOT failed)
        set(PRISM_COMMIT "${commit}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no WORKING_DIRECTORY "${SOURCE_DIR}"
            OUTPUT_VARIABLE changes OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(changes)
            string(APPEND PRISM_COMMIT "-modified")
        endif()
    endif()
endif()
string(TIMESTAMP PRISM_BUILD_DATE "%Y-%m-%d" UTC)
configure_file("${SOURCE_DIR}/src/prism_version.h.in" "${OUTPUT}" @ONLY)
