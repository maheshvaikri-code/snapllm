# Builds the OpenSSL that is linked into the downloads, so that they need none on the computer.
#
#   cmake -DTO=build_openssl -P external/openssl/build.cmake
#   cmake -S . -B build -DSNAPLLM_HTTPS=ON -DOPENSSL_ROOT_DIR="$PWD/build_openssl" -DOPENSSL_USE_STATIC_LIBS=ON
#
# With -DFROM=file:///folder/openssl-….tar.gz, it uses a file that is already there.
# Needs Perl, on Windows also Visual Studio. For another version, change the next two lines and
# external/libraries.json. Use only versions with long-term support: a download is used for a long time.
set(VERSION 3.5.10)
set(SHA256 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03)
# The assembler for Windows. The checksum is also in vcpkg, in vcpkg_find_acquire_program(NASM).cmake.
set(NASM_VERSION 3.01)
set(NASM_SHA512 771c238ddb17c98d5736ccaba4ade1d1601d896f09e588489cb43a4f6381bc0ae14d1869f5316fe94f847f54867e65cf12665529b1e7ad88e5e7d3e162719a4f)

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

# Tries each address up to three times
function(load file kind sum)
    foreach(attempt RANGE 1 3)
        foreach(address IN LISTS ARGN)
            file(DOWNLOAD "${address}" "${file}" TLS_VERIFY ON INACTIVITY_TIMEOUT 60 STATUS result)
            list(GET result 0 failed)
            if(NOT failed)
                file(${kind} "${file}" actual)
                if(actual STREQUAL sum)
                    return()
                endif()
                set(result "It is not the expected file")
            endif()
            message(STATUS "${address}: ${result}")
        endforeach()
    endforeach()
    message(FATAL_ERROR "A file could not be downloaded")
endfunction()

set(work "${TO}/work")
file(REMOVE_RECURSE "${work}")
if(NOT FROM)
    set(FROM "https://github.com/openssl/openssl/releases/download/openssl-${VERSION}/openssl-${VERSION}.tar.gz")
endif()
load("${work}/openssl.tar.gz" SHA256 ${SHA256} "${FROM}")
file(ARCHIVE_EXTRACT INPUT "${work}/openssl.tar.gz" DESTINATION "${work}")
set(source "${work}/openssl-${VERSION}")

# No settings file and no plug-ins are read: whoever can write to their folder could run code in SnapLLM.
set(options no-shared no-module no-dso no-autoload-config no-legacy no-apps no-tests no-docs)
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)

if(CMAKE_HOST_WIN32)
    find_program(PERL perl HINTS C:/Strawberry/perl/bin REQUIRED)  # Not the one of Git, which OpenSSL refuses
    find_program(NASM nasm PATHS "C:/Program Files/NASM" C:/Strawberry/c/bin)
    if(NOT NASM)  # Without it, AES is slower and its duration depends on the key
        load("${work}/nasm.zip" SHA512 ${NASM_SHA512}
             "https://www.nasm.us/pub/nasm/releasebuilds/${NASM_VERSION}/win64/nasm-${NASM_VERSION}-win64.zip"
             "https://vcpkg.github.io/assets/nasm/nasm-${NASM_VERSION}-win64.zip")
        file(ARCHIVE_EXTRACT INPUT "${work}/nasm.zip" DESTINATION "${work}")
        set(NASM "${work}/nasm-${NASM_VERSION}/nasm.exe")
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
