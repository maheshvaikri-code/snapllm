# Builds the OpenSSL that is linked into the downloads, so that they need none on the computer.
#
#   cmake -DTO=build_openssl -P external/openssl/build.cmake
#   cmake -S . -B build -DSNAPLLM_HTTPS=ON -DOPENSSL_ROOT_DIR="$PWD/build_openssl" -DOPENSSL_USE_STATIC_LIBS=ON
#
# With -DFROM=file:///folder/openssl-….tar.gz, it uses a file that is already there.
# Needs Perl, on Windows also NASM and Visual Studio. For another version, change the next two lines and
# external/libraries.json. Use only versions with long-term support: a download is used for a long time.
set(VERSION 3.5.10)
set(SHA256 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03)

cmake_minimum_required(VERSION 3.19)
if(NOT TO)
    message(FATAL_ERROR "Usage: cmake -DTO=<folder> -P external/openssl/build.cmake")
endif()
get_filename_component(TO "${TO}" ABSOLUTE)
if(EXISTS "${TO}/version" AND EXISTS "${TO}/include/openssl/ssl.h")
    file(READ "${TO}/version" there)
    if(there STREQUAL SHA256)
        message(STATUS "OpenSSL ${VERSION} is already in ${TO}")
        return()
    endif()
endif()

set(work "${TO}/work")
file(REMOVE_RECURSE "${work}")
if(NOT FROM)
    set(FROM "https://github.com/openssl/openssl/releases/download/openssl-${VERSION}/openssl-${VERSION}.tar.gz")
endif()
foreach(attempt RANGE 1 3)
    file(DOWNLOAD "${FROM}" "${work}/openssl.tar.gz" TLS_VERIFY ON INACTIVITY_TIMEOUT 60 STATUS result)
    list(GET result 0 failed)
    if(NOT failed)
        break()
    endif()
    message(STATUS "The download failed: ${result}")
endforeach()
file(SHA256 "${work}/openssl.tar.gz" actual)
if(failed OR NOT actual STREQUAL SHA256)
    message(FATAL_ERROR "OpenSSL could not be downloaded, or is not the expected file: ${FROM}")
endif()
file(ARCHIVE_EXTRACT INPUT "${work}/openssl.tar.gz" DESTINATION "${work}")
set(source "${work}/openssl-${VERSION}")

# No settings file and no plug-ins are read: whoever can write to their folder could run code in SnapLLM.
set(options no-shared no-module no-dso no-autoload-config no-legacy no-apps no-tests no-docs)
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)

if(CMAKE_HOST_WIN32)
    find_program(PERL perl HINTS C:/Strawberry/perl/bin REQUIRED)  # Not the one of Git, which OpenSSL refuses
    find_program(NASM nasm PATHS "C:/Program Files/NASM" C:/Strawberry/c/bin)
    if(NOT NASM)  # Without it, AES is slower and its duration depends on the key
        message(FATAL_ERROR "NASM is missing")
    endif()
    set(program_files "ProgramFiles(x86)")
    execute_process(COMMAND "$ENV{${program_files}}/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products *
                            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
                    OUTPUT_VARIABLE studio OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    file(TO_CMAKE_PATH "${studio}" studio)
    get_filename_component(perl_folder "${PERL}" DIRECTORY)
    get_filename_component(nasm_folder "${NASM}" DIRECTORY)
    file(TO_NATIVE_PATH "${perl_folder}" perl_folder)
    file(TO_NATIVE_PATH "${nasm_folder}" nasm_folder)
    string(REPLACE ";" " " options "${options}")
    # /MD: the same runtime library as SnapLLM. Only administrators can write to the folder in --openssldir.
    file(WRITE "${source}/snapllm.bat" "@echo off
call \"${studio}/VC/Auxiliary/Build/vcvars64.bat\" || exit /b 1
set \"PATH=${perl_folder};${nasm_folder};%PATH%\"
perl Configure VC-WIN64A ${options} /MD \"--prefix=${TO}\" \"--openssldir=C:\\Program Files\\Common Files\\SSL\" || exit /b 1
nmake /nologo /S build_libs || exit /b 1
nmake /nologo /S install_dev || exit /b 1
")
    execute_process(COMMAND cmd /c snapllm.bat WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
else()
    execute_process(COMMAND ./Configure ${options} "--prefix=${TO}" --libdir=lib --openssldir=/etc/ssl
                    WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND make -s build_generated WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)  # Before -j: it can read half a header
    execute_process(COMMAND make -s -j ${cores} build_libs WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND make -s install_dev WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
endif()

file(REMOVE_RECURSE "${work}")
file(WRITE "${TO}/version" "${SHA256}")
message(STATUS "OpenSSL ${VERSION} is in ${TO}")
