# The PS5's toolchain: the payload SDK's (PS5_PAYLOAD_SDK, /opt/ps5-payload-sdk unless it is set), with clang
# called directly. The SDK's prospero-clang is a shell script that takes most of a second a call to add the
# flags below; the port has some 25,000 sources.
if(DEFINED ENV{PS5_PAYLOAD_SDK})
    set(KHDAYS_PS5_SDK "$ENV{PS5_PAYLOAD_SDK}")
else()
    set(KHDAYS_PS5_SDK "/opt/ps5-payload-sdk")
endif()
include("${KHDAYS_PS5_SDK}/toolchain/prospero.cmake")
set(CMAKE_VERBOSE_MAKEFILE OFF CACHE BOOL "" FORCE)

# The LLVM the SDK's own scripts use.
if(NOT KHDAYS_PS5_LLVM)
    execute_process(COMMAND "${KHDAYS_PS5_SDK}/bin/prospero-llvm-config" --bindir
                    OUTPUT_VARIABLE KHDAYS_PS5_LLVM OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(KHDAYS_PS5_LLVM "${KHDAYS_PS5_LLVM}" CACHE PATH "The LLVM tools the PS5 build uses")
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES KHDAYS_PS5_LLVM)
foreach(language C ASM)
    set(CMAKE_${language}_COMPILER "${KHDAYS_PS5_LLVM}/clang" CACHE PATH "" FORCE)
endforeach()
set(CMAKE_CXX_COMPILER "${KHDAYS_PS5_LLVM}/clang++" CACHE PATH "" FORCE)
set(CMAKE_AR "${KHDAYS_PS5_LLVM}/llvm-ar" CACHE PATH "" FORCE)
set(CMAKE_RANLIB "${KHDAYS_PS5_LLVM}/llvm-ranlib" CACHE PATH "" FORCE)
foreach(language C CXX ASM)
    set(CMAKE_${language}_COMPILER_TARGET x86_64-sie-ps5)
    set(CMAKE_${language}_COMPILER_AR "${CMAKE_AR}" CACHE PATH "" FORCE)
    set(CMAKE_${language}_COMPILER_RANLIB "${CMAKE_RANLIB}" CACHE PATH "" FORCE)
    # prospero-clang's flags
    set(CMAKE_${language}_FLAGS_INIT
        "-fvisibility-nodllstorageclass=default -isysroot ${KHDAYS_PS5_SDK} -isystem ${KHDAYS_PS5_SDK}/target/include -fno-stack-protector -fno-plt -femulated-tls -Wno-unused-command-line-argument")
endforeach()
# libc++'s headers come before the C library's, which they wrap
string(PREPEND CMAKE_CXX_FLAGS_INIT "-nostdinc++ -isystem ${KHDAYS_PS5_SDK}/target/include/c++/v1 -frtti -fexceptions ")
set(CMAKE_SYSROOT "${KHDAYS_PS5_SDK}")
# ... and its link: its startup code, C library and system modules (-B: where clang finds prospero-lld)
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-B${KHDAYS_PS5_SDK}/bin -L${KHDAYS_PS5_SDK}/target/lib -L${KHDAYS_PS5_SDK}/target/user/homebrew/lib")
set(khdays_ps5_libraries "${KHDAYS_PS5_SDK}/target/lib/crt1.o -lc -lkernel_web -lSceLibcInternal -lSceNet")
set(CMAKE_C_STANDARD_LIBRARIES "${khdays_ps5_libraries}" CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD_LIBRARIES "-lc++ -lc++abi -lunwind ${khdays_ps5_libraries}" CACHE STRING "" FORCE)
