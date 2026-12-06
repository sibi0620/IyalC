cmake_minimum_required(VERSION 3.20)
project(IyalC VERSION 0.12.1 LANGUAGES C CXX)
add_compile_definitions(IYAL_VERSION="${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Portable warning flags
if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Option to build without LLVM for frontend-only testing if needed
option(IYAL_ENABLE_LLVM "Enable LLVM backend (Phase 4+)" ON)

if(IYAL_ENABLE_LLVM)
    find_package(LLVM CONFIG)
    if(LLVM_FOUND)
        message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION} at ${LLVM_DIR}")
        message(STATUS "LLVM_INCLUDE_DIRS=${LLVM_INCLUDE_DIRS}, DYLIB=${LLVM_LINK_LLVM_DYLIB}")
        add_compile_definitions(IYAL_HAS_LLVM=1)
    else()
        message(WARNING "LLVM not found via find_package(LLVM). Building frontend-only.")
        set(IYAL_ENABLE_LLVM OFF)
    endif()
endif()

# Include root
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src)

# Runtime ABI bridge (minimal portable socket/OS helpers)
add_library(iyal_rt STATIC runtime/iyal_rt.c)
if(WIN32)
    target_link_libraries(iyal_rt PUBLIC ws2_32)
endif()

# Phase 2: Lexer + Parser
add_library(iyal_lexer STATIC
    src/lexer/Lexer.cpp
)

add_library(iyal_parser STATIC
    src/parser/Parser.cpp
)
target_link_libraries(iyal_parser PUBLIC iyal_lexer)

add_executable(test_phase2 tests/test_phase2.cpp)
target_link_libraries(test_phase2 PRIVATE iyal_parser)
add_test(NAME Phase2_LexerParser COMMAND test_phase2)

# Phase 3: Semantic Analysis
add_library(iyal_semantics STATIC
    src/semantics/MIRBuilder.cpp
    src/semantics/SemanticAnalyzer.cpp
    src/semantics/ModuleLoader.cpp
)
target_include_directories(iyal_semantics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(iyal_semantics PUBLIC IYAL_BUILTIN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iyal_semantics PUBLIC iyal_parser)

add_executable(test_phase3 tests/test_phase3.cpp)
target_link_libraries(test_phase3 PRIVATE iyal_semantics)
add_test(NAME Phase3_Semantics COMMAND test_phase3)

# Phase 4: LLVM IR Code Generation
if(IYAL_ENABLE_LLVM)
    add_library(iyal_codegen STATIC
        src/codegen/CodeGen.cpp
    )
    if(LLVM_INCLUDE_DIRS)
        target_include_directories(iyal_codegen PUBLIC ${LLVM_INCLUDE_DIRS})
    elseif(LLVM_INCLUDE_DIR)
        target_include_directories(iyal_codegen PUBLIC ${LLVM_INCLUDE_DIR})
    else()
        target_include_directories(iyal_codegen PUBLIC "${LLVM_INSTALL_PREFIX}/include")
    endif()
    separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
    target_compile_definitions(iyal_codegen PUBLIC ${LLVM_DEFINITIONS_LIST})
    if(TARGET LLVM OR LLVM_LINK_LLVM_DYLIB)
        target_link_libraries(iyal_codegen PUBLIC iyal_semantics iyal_rt LLVM)
    else()
        llvm_map_components_to_libnames(IYAL_LLVM_CORE_LIBS
            core support irreader target passes native orcjit
        )
        target_link_libraries(iyal_codegen PUBLIC iyal_semantics iyal_rt ${IYAL_LLVM_CORE_LIBS})
    endif()

    add_executable(test_phase4 tests/test_phase4.cpp)
    target_link_libraries(test_phase4 PRIVATE iyal_codegen)
    add_test(NAME Phase4_CodeGen COMMAND test_phase4)

    # Phase 5: Optimization
    add_executable(test_phase5 tests/test_phase5.cpp)
    target_link_libraries(test_phase5 PRIVATE iyal_codegen)
    add_test(NAME Phase5_Optimization COMMAND test_phase5)

    # Phase 6: OOP Support
    add_executable(test_phase6 tests/test_phase6.cpp)
    target_link_libraries(test_phase6 PRIVATE iyal_codegen)
    add_test(NAME Phase6_OOP COMMAND test_phase6)
endif()

# Phase 7: Diagnostics
add_library(iyal_diagnostics STATIC
    src/diagnostics/DiagnosticEngine.cpp
)
target_link_libraries(iyal_diagnostics PUBLIC iyal_lexer)

add_executable(test_phase7 tests/test_phase7.cpp)
target_link_libraries(test_phase7 PRIVATE iyal_diagnostics iyal_semantics)
add_test(NAME Phase7_Diagnostics COMMAND test_phase7)

# Language Server (iyal-lsp)
add_executable(iyal-lsp src/lsp/main.cpp)
target_link_libraries(iyal-lsp PRIVATE iyal_semantics iyal_diagnostics)
if(WIN32)
    target_sources(iyal-lsp PRIVATE assets/iyal-lsp.rc)
endif()

# Code Formatter (iyal-fmt)
add_executable(iyal-fmt src/fmt/main.cpp)
if(WIN32)
    target_sources(iyal-fmt PRIVATE assets/iyal-fmt.rc)
endif()

# Phase 8: Compiler Pipeline & CLI Driver
if(IYAL_ENABLE_LLVM)
    add_library(iyal_compiler STATIC
        src/compiler/BuildCache.cpp
        src/compiler/CompilerPipeline.cpp
        src/compiler/EffiBindgen.cpp
        src/compiler/ProjectManifest.cpp
        src/compiler/Toolchain.cpp
    )
    target_link_libraries(iyal_compiler PUBLIC iyal_codegen iyal_diagnostics)

    add_executable(iyalc src/driver/main.cpp)
    target_link_libraries(iyalc PRIVATE iyal_compiler)
    if(WIN32)
        target_sources(iyalc PRIVATE assets/iyal.rc)
    endif()

    add_executable(test_phase8 tests/test_phase8.cpp)
    target_link_libraries(test_phase8 PRIVATE iyal_codegen)
    add_test(NAME Phase8_FFI_NativeExec COMMAND test_phase8)

    # Phase 9: End-to-End Standard Library + Driver Test
    add_test(
        NAME Phase9_StdLib_EndToEnd
        COMMAND $<TARGET_FILE:iyalc> ${CMAKE_CURRENT_SOURCE_DIR}/examples/target_program.iyal -O2 -o ${CMAKE_CURRENT_BINARY_DIR}/target_program${CMAKE_EXECUTABLE_SUFFIX}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    # v0.3.0 Features (Arrays, Compound/Bitwise, Globals, Defer, Lambdas, Tagged Unions)
    add_executable(test_v03_features tests/test_v03_features.cpp)
    target_link_libraries(test_v03_features PRIVATE iyal_codegen)
    add_test(NAME V03_BasicAndAdvancedFeatures COMMAND test_v03_features)

    # v0.4.0 Features (Generics <T>, <K, V>, Stack Memory, Adukku<T>, Attavanai<K, V>)
    add_executable(test_v04_generics_collections tests/test_v04_generics_collections.cpp)
    target_link_libraries(test_v04_generics_collections PRIVATE iyal_codegen)
    add_test(
        NAME V04_GenericsStackHashTable
        COMMAND test_v04_generics_collections
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    # v0.5.0 Features (Modern sorgal {ptr, len} + c_sorgal! / sorgal! macros)
    add_executable(test_v05_modern_sorgal tests/test_v05_modern_sorgal.cpp)
    target_link_libraries(test_v05_modern_sorgal PRIVATE iyal_codegen)
    add_test(
        NAME V05_ModernSorgalAndMacro
        COMMAND test_v05_modern_sorgal
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    # v0.6.0 Features (Pure-Iyal IO, OS, Syscalls, Net, Memory, Arrays + Compiler Perf)
    add_executable(test_v06_stdlib_perf tests/test_v06_stdlib_perf.cpp)
    target_link_libraries(test_v06_stdlib_perf PRIVATE iyal_codegen iyal_rt)
    add_test(
        NAME V06_StdLibsAndCompilerPerf
        COMMAND test_v06_stdlib_perf
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_executable(test_v07_milestone1 tests/test_v07_milestone1.cpp)
    target_link_libraries(test_v07_milestone1 PRIVATE iyal_codegen)
    target_compile_definitions(test_v07_milestone1 PRIVATE IYAL_BUILD_BIN_DIR="$<TARGET_FILE_DIR:iyalc>")
    add_dependencies(test_v07_milestone1 iyalc iyal-lsp)
    add_test(
        NAME V07_AllMilestones
        COMMAND test_v07_milestone1
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_executable(test_v08_features tests/test_v08_features.cpp)
    target_link_libraries(test_v08_features PRIVATE iyal_codegen)
    target_compile_definitions(test_v08_features PRIVATE IYAL_BUILD_BIN_DIR="$<TARGET_FILE_DIR:iyalc>")
    add_dependencies(test_v08_features iyalc iyal-fmt)
    add_test(
        NAME V08_Features
        COMMAND test_v08_features
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_executable(test_v09_features tests/test_v09_features.cpp)
    target_link_libraries(test_v09_features PRIVATE iyal_codegen)
    target_compile_definitions(test_v09_features PRIVATE IYAL_BUILD_BIN_DIR="$<TARGET_FILE_DIR:iyalc>")
    add_dependencies(test_v09_features iyalc iyal-fmt iyal-lsp)
    add_test(
        NAME V09_GameSystemsNetApp
        COMMAND test_v09_features
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_executable(test_v10_imports_arch tests/test_v10_imports_arch.cpp)
    target_link_libraries(test_v10_imports_arch PRIVATE iyal_compiler)
    target_compile_definitions(test_v10_imports_arch PRIVATE IYAL_BUILD_BIN_DIR="$<TARGET_FILE_DIR:iyalc>")
    add_dependencies(test_v10_imports_arch iyalc)
    add_test(
        NAME V10_ImportSystemAndArchitecture
        COMMAND test_v10_imports_arch
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_executable(test_v11_next_gen tests/test_v11_next_gen.cpp)
    target_link_libraries(test_v11_next_gen PRIVATE iyal_compiler)
    target_compile_definitions(test_v11_next_gen PRIVATE IYAL_BUILD_BIN_DIR="$<TARGET_FILE_DIR:iyalc>")
    add_dependencies(test_v11_next_gen iyalc iyal-fmt iyal-lsp)
    add_test(
        NAME V11_NextGenFeatures
        COMMAND test_v11_next_gen
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    install(TARGETS iyalc RUNTIME DESTINATION bin)
endif()

install(TARGETS iyal-lsp iyal-fmt RUNTIME DESTINATION bin)
install(DIRECTORY std runtime DESTINATION .)
install(FILES assets/iyal.ico assets/iyal-lsp.ico assets/iyal-fmt.ico assets/iyal.svg assets/iyal-file.svg assets/iyal-lsp.svg assets/iyal-fmt.svg DESTINATION share/iyal/icons)

enable_testing()
