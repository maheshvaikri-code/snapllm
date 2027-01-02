# =============================================================================
# SnapLLM Source Build Configuration
# =============================================================================

# Core source files
set(SNAPLLM_SOURCES
    vpid_workspace.cpp
    vpid_tensor_cache.cpp
    dequant_cache.cpp
    vpid_hot_cache.cpp
    vpid_bridge.cpp
    gpu_offload.cpp
    chat_session.cpp            # Chat with reuse and compaction
    model_manager.cpp
    request_router.cpp
    daemon_manager.cpp
    listening_port.cpp          # One port for one server
    context_manager.cpp         # vPID L2 - KV Cache persistence
    file_cache_store.cpp        # vPID L2 - File-based cache storage
    tiered_memory_allocator.cpp # vPID L2 - GPU/CPU tiered memory allocation
    auto_tiering.cpp            # vPID L2 - Automatic tier promotion/demotion
    compression.cpp             # vPID L2 - LZ4/ZSTD compression for KV cache
    model_context_registry.cpp  # vPID L2 - Auto model-context association
    prefetch_engine.cpp
    validation.cpp
    workspace_metadata.cpp
    unified_model_manager.cpp
    server_limits.cpp
    answer_format.cpp           # JSON answers and required tool calls
    access_control.cpp          # Named API keys, limits and token usage
    alert_rules.cpp             # What is worth an alert, and what a webhook gets
    trace_format.cpp            # What a trace is and how it is sent
    traces.cpp                  # Sends traces to a monitoring tool
    outgoing_posts.cpp          # Sends JSON to addresses that an admin has entered
    alerts.cpp                  # Looks for problems and reports them to webhooks
    backup.cpp                  # Backup and restore
    audit_log.cpp               # Changes to the server and refused keys
    audit_format.cpp            # What its entries look like for other programs
    audit_forwarder.cpp         # Sends them, for example to Splunk
    model_hub.cpp               # Models on Hugging Face
    hub_account.cpp             # The token of an account there
    model_advice.cpp            # Which models this computer can run
    computer.cpp                # Its memory, and how fast it is
    model_downloads.cpp         # Downloads them into the models folder
    server_downloads.cpp        # Endpoints for that
    server_certificate.cpp      # Answers https:// itself
    trusted_certificates.cpp    # Finds the certificates that this computer trusts
    server_audit.cpp            # Endpoints for that
    chat_engine.cpp             # Several chats with one model at the same time
    document_search.cpp         # Passages of documents that fit a question
    document_store.cpp          # Collections of documents on disk
    document_keys.cpp           # Encrypts them, and contexts
    context_file.cpp            # Saved contexts, encrypted
    guardrails.cpp              # Finds secrets and personal data in requests
    reply_cache.cpp             # Replies for requests that come again
    draft.cpp                   # Guesses how a reply goes on
    embedding_engine.cpp        # Texts as vectors
    embedding_request.cpp       # What /v1/embeddings receives and returns
    audio_request.cpp           # What /v1/audio/... receives and returns
    speech_engine.cpp           # Models that listen or speak
    server_audio.cpp            # Speech to text, text to speech
    image_request.cpp           # What /v1/images/generations receives
    ranking_request.cpp         # What /v1/rerank receives and returns
    responses_api.cpp           # What /v1/responses receives and returns
    inference_gate.cpp          # How much runs on the GPU at the same time
    load_balancing.cpp          # Which model of a route answers
    conversation.cpp            # Recognises a conversation
    model_routes.cpp            # Names that stand for a list of models
    metrics.cpp                 # Counters for Prometheus
    remote_address.cpp          # Which addresses may be connected to
    remote_servers.cpp          # Models on vLLM, SGLang, Ollama or another SnapLLM
    reply_parser.cpp            # Tool calls and reasoning in replies
    chat_pictures.cpp           # Pictures in chat messages
    tool_messages.cpp           # Tools, tool calls and results in requests
    servers_file.cpp            # Stored settings of other servers
    mcp.cpp                     # Messages of the Model Context Protocol
    batches.cpp                 # Files with requests that are answered in the background
    server_batches.cpp          # Endpoints for them
    tool_servers_file.cpp       # Stored settings of tool servers
    tool_servers.cpp            # Servers whose tools models can use
    server_tools.cpp            # Endpoints for tools
    sign_on.cpp                 # Signing in with a company account
    sign_on_rules.cpp           # Who may sign in, and stored settings of it
    server.cpp
    server_traces.cpp           # Traces of requests, and their settings
    server_alerts.cpp           # Alert and webhook endpoints
    server_access.cpp           # Named API key and usage endpoints
    server_guardrails.cpp       # Guardrails in requests, and their settings
    server_documents.cpp        # Endpoints for collections of documents
    server_sign_on.cpp          # Single sign-on endpoints
    server_scim.cpp             # Accounts that the login provider sends
    scim.cpp                    # What these accounts mean
    ${CMAKE_BINARY_DIR}/generated/openapi.cpp
)

# The server returns its API description, so the file becomes part of the program.
# As numbers, because MSVC limits the length of text in source files.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/docs/openapi.json)
file(READ ${CMAKE_SOURCE_DIR}/docs/openapi.json OPENAPI_BYTES HEX)
string(REGEX REPLACE "(..)" "0x\\1," OPENAPI_BYTES "${OPENAPI_BYTES}")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/generated/openapi.cpp CONTENT
"#include \"${CMAKE_SOURCE_DIR}/src/openapi.h\"
namespace snapllm {
const unsigned char kOpenApi[] = {${OPENAPI_BYTES}};
const std::size_t kOpenApiSize = sizeof(kOpenApi);
}
")

# Security policy helpers are isolated so their unit tests do not need the
# model runtime or third-party inference libraries.
add_library(snapllm_server_security OBJECT client_address.cpp saved_file.cpp server_security.cpp)
if(WIN32)
    target_link_libraries(snapllm_server_security PUBLIC ws2_32)
endif()
target_include_directories(snapllm_server_security
    PUBLIC ${CMAKE_SOURCE_DIR}/include
    PRIVATE ${CMAKE_SOURCE_DIR}/external
)
target_compile_options(snapllm_server_security PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)

# Encrypts stored API keys and backups
add_library(snapllm_encryption OBJECT
    encryption.cpp
    ${CMAKE_SOURCE_DIR}/external/monocypher/monocypher.c
)
target_include_directories(snapllm_encryption
    PUBLIC ${CMAKE_SOURCE_DIR}/include
    PRIVATE ${CMAKE_SOURCE_DIR}/external
)
set_target_properties(snapllm_encryption PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Add diffusion support if enabled
if(SNAPLLM_HAS_DIFFUSION)
    list(APPEND SNAPLLM_SOURCES diffusion_bridge.cpp)
    message(STATUS "Adding diffusion_bridge.cpp to build")
endif()

# Add multimodal support if enabled
if(SNAPLLM_HAS_MULTIMODAL)
    list(APPEND SNAPLLM_SOURCES multimodal_bridge.cpp)
    message(STATUS "Adding multimodal_bridge.cpp to build")
endif()

# =============================================================================
# Create SnapLLM Library
# =============================================================================
add_library(snapllm STATIC ${SNAPLLM_SOURCES})
set_target_properties(snapllm PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(snapllm PRIVATE
    ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
)

# Link core dependencies
target_link_libraries(snapllm
    PUBLIC
        llama
    PRIVATE
        snapllm_server_security
        snapllm_encryption
        vendor::hash
)

# Add diffusion library if enabled
if(SNAPLLM_HAS_DIFFUSION)
    target_link_libraries(snapllm PUBLIC stable-diffusion stb_image)
    target_compile_definitions(snapllm PUBLIC SNAPLLM_HAS_DIFFUSION=1)
endif()

# Add multimodal library if enabled
if(SNAPLLM_HAS_MULTIMODAL)
    target_link_libraries(snapllm PUBLIC mtmd)
    target_compile_definitions(snapllm PUBLIC SNAPLLM_HAS_MULTIMODAL=1)
endif()

if(SNAPLLM_CUDA)
    target_compile_definitions(snapllm PRIVATE SNAPLLM_HAS_CUDA=1)
elseif(GGML_METAL)
    target_compile_definitions(snapllm PRIVATE SNAPLLM_HAS_METAL=1)
endif()
if(SNAPLLM_VULKAN)
    target_compile_definitions(snapllm PRIVATE SNAPLLM_HAS_VULKAN=1)
endif()
if(SNAPLLM_ROCM)
    target_compile_definitions(snapllm PRIVATE SNAPLLM_HAS_ROCM=1)
endif()

# https:// to and from other programs. Off by default: a program that needs OpenSSL does
# not start on computers without it, unless it is linked statically. The downloads do that,
# with external/openssl/build.cmake.
if(SNAPLLM_HTTPS)
    file(TO_CMAKE_PATH "${OPENSSL_ROOT_DIR}" OPENSSL_ROOT_DIR)  # It can have backslashes on Windows
    find_package(OpenSSL 3.0 REQUIRED)
    target_link_libraries(snapllm PRIVATE OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(snapllm PRIVATE SNAPLLM_HAS_HTTPS=1)
    if(APPLE)
        target_link_libraries(snapllm PRIVATE "-framework CoreFoundation" "-framework Security")
    endif()
endif()

# OpenMP support
if(OpenMP_CXX_FOUND)
    target_link_libraries(snapllm PUBLIC OpenMP::OpenMP_CXX)
endif()

# Platform-specific libraries
if(WIN32)
    # Windows socket library for HTTP server
    target_link_libraries(snapllm PUBLIC ws2_32)
else()
    target_link_libraries(snapllm PRIVATE pthread ${CMAKE_DL_LIBS})  # The latter for the NVIDIA driver
endif()

# =============================================================================
# Include Directories
# =============================================================================
target_include_directories(snapllm
    PUBLIC
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/generated
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/include
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/ggml/include
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/ggml/src
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/src
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/nlohmann
)

# Add stable-diffusion.cpp includes if enabled
if(SNAPLLM_HAS_DIFFUSION)
    target_include_directories(snapllm
        PUBLIC
            ${CMAKE_SOURCE_DIR}/external/stable-diffusion.cpp
            ${CMAKE_SOURCE_DIR}/external/stable-diffusion.cpp/thirdparty
    )
endif()

# Add mtmd includes if enabled
if(SNAPLLM_HAS_MULTIMODAL)
    target_include_directories(snapllm
        PUBLIC
            ${CMAKE_SOURCE_DIR}/external/llama.cpp/tools/mtmd
            ${CMAKE_SOURCE_DIR}/external/stb
    )
endif()

# =============================================================================
# Compile Options
# =============================================================================
target_compile_options(snapllm PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /wd4100 /wd4244 /wd4267>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)

# Suppress specific warnings that come from external dependencies
if(MSVC)
    target_compile_definitions(snapllm PRIVATE
        _CRT_SECURE_NO_WARNINGS
        _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS
    )
endif()

# =============================================================================
# CLI Executable
# =============================================================================

# Windows resource file for application icon and version info
if(WIN32)
    set(SNAPLLM_RC_FILE ${CMAKE_CURRENT_SOURCE_DIR}/snapllm.rc)
    if(EXISTS ${SNAPLLM_RC_FILE})
        message(STATUS "Including Windows resource file: ${SNAPLLM_RC_FILE}")
        add_executable(snapllm_cli main.cpp ${SNAPLLM_RC_FILE})
    else()
        message(STATUS "Windows resource file not found, building without icon")
        add_executable(snapllm_cli main.cpp)
    endif()
else()
    add_executable(snapllm_cli main.cpp)
endif()

target_link_libraries(snapllm_cli PRIVATE snapllm)
set_target_properties(snapllm_cli PROPERTIES
    OUTPUT_NAME snapllm
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)

# Ensure output goes to unified bin directory for all configs
foreach(CONFIG_TYPE Release Debug RelWithDebInfo MinSizeRel)
    string(TOUPPER ${CONFIG_TYPE} CONFIG_TYPE_UPPER)
    set_target_properties(snapllm_cli PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${CONFIG_TYPE_UPPER} ${CMAKE_BINARY_DIR}/bin
    )
endforeach()

# =============================================================================
# Tests
# =============================================================================
if(BUILD_TESTING)
    add_executable(snapllm_server_security_test
        ${CMAKE_SOURCE_DIR}/tests/server_security_test.cpp
    )
    target_link_libraries(snapllm_server_security_test PRIVATE snapllm_server_security)
    target_compile_options(snapllm_server_security_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME server_security COMMAND snapllm_server_security_test)

    add_executable(snapllm_client_address_test ${CMAKE_SOURCE_DIR}/tests/client_address_test.cpp)
    target_link_libraries(snapllm_client_address_test PRIVATE snapllm_server_security)

    add_executable(snapllm_access_control_test
        ${CMAKE_SOURCE_DIR}/tests/access_control_test.cpp
        access_control.cpp
    )
    target_include_directories(snapllm_access_control_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_access_control_test PRIVATE
        snapllm_server_security vendor::hash)
    if(NOT WIN32)
        target_link_libraries(snapllm_access_control_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_access_control_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME access_control COMMAND snapllm_access_control_test)

    add_executable(snapllm_model_routes_test
        ${CMAKE_SOURCE_DIR}/tests/model_routes_test.cpp
        load_balancing.cpp
        model_routes.cpp
    )
    target_link_libraries(snapllm_model_routes_test PRIVATE snapllm_server_security)
    add_executable(snapllm_load_balancing_test
        ${CMAKE_SOURCE_DIR}/tests/load_balancing_test.cpp
        conversation.cpp
        load_balancing.cpp
        reply_parser.cpp
    )
    target_link_libraries(snapllm_load_balancing_test PRIVATE snapllm_server_security)
    add_executable(snapllm_inference_gate_test
        ${CMAKE_SOURCE_DIR}/tests/inference_gate_test.cpp
        inference_gate.cpp
    )
    target_link_libraries(snapllm_inference_gate_test PRIVATE snapllm_server_security)
    add_executable(snapllm_metrics_test
        ${CMAKE_SOURCE_DIR}/tests/metrics_test.cpp
        metrics.cpp
    )
    target_include_directories(snapllm_metrics_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_trusted_certificates_test
        ${CMAKE_SOURCE_DIR}/tests/trusted_certificates_test.cpp
    )
    target_link_libraries(snapllm_trusted_certificates_test PRIVATE snapllm)
    add_test(NAME trusted_certificates COMMAND snapllm_trusted_certificates_test)

    add_executable(snapllm_remote_address_test
        ${CMAKE_SOURCE_DIR}/tests/remote_address_test.cpp
        remote_address.cpp
    )
    target_link_libraries(snapllm_remote_address_test PRIVATE snapllm_server_security)
    if(WIN32)
        target_link_libraries(snapllm_remote_address_test PRIVATE ws2_32)
    endif()
    add_executable(snapllm_reply_parser_test
        ${CMAKE_SOURCE_DIR}/tests/reply_parser_test.cpp
        reply_parser.cpp
    )
    target_include_directories(snapllm_reply_parser_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_tool_messages_test
        ${CMAKE_SOURCE_DIR}/tests/tool_messages_test.cpp
        tool_messages.cpp
        chat_pictures.cpp
        reply_parser.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_tool_messages_test PRIVATE snapllm_server_security)
    add_executable(snapllm_embedding_request_test
        ${CMAKE_SOURCE_DIR}/tests/embedding_request_test.cpp
        embedding_request.cpp
    )
    target_include_directories(snapllm_embedding_request_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_draft_test ${CMAKE_SOURCE_DIR}/tests/draft_test.cpp draft.cpp)
    target_include_directories(snapllm_draft_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_image_request_test
        ${CMAKE_SOURCE_DIR}/tests/image_request_test.cpp
        image_request.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_image_request_test PRIVATE snapllm_server_security)
    if(SNAPLLM_HAS_DIFFUSION)
        target_link_libraries(snapllm_image_request_test PRIVATE stable-diffusion)
        target_compile_definitions(snapllm_image_request_test PRIVATE SNAPLLM_TEST_IMAGE_LIBRARY=1)
    endif()
    add_executable(snapllm_chat_pictures_test
        ${CMAKE_SOURCE_DIR}/tests/chat_pictures_test.cpp
        chat_pictures.cpp
        responses_api.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_chat_pictures_test PRIVATE snapllm_server_security)
    add_executable(snapllm_scim_test
        ${CMAKE_SOURCE_DIR}/tests/scim_test.cpp
        scim.cpp
    )
    target_include_directories(snapllm_scim_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_mcp_test
        ${CMAKE_SOURCE_DIR}/tests/mcp_test.cpp
        mcp.cpp
        server_limits.cpp
        tool_servers_file.cpp
    )
    target_include_directories(snapllm_mcp_test PRIVATE ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(snapllm_mcp_test PRIVATE snapllm_server_security snapllm_encryption)
    add_executable(snapllm_audio_request_test
        ${CMAKE_SOURCE_DIR}/tests/audio_request_test.cpp
        audio_request.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_audio_request_test PRIVATE snapllm_server_security)
    add_executable(snapllm_ranking_request_test
        ${CMAKE_SOURCE_DIR}/tests/ranking_request_test.cpp
        ranking_request.cpp
    )
    target_include_directories(snapllm_ranking_request_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_responses_api_test
        ${CMAKE_SOURCE_DIR}/tests/responses_api_test.cpp
        responses_api.cpp
    )
    target_include_directories(snapllm_responses_api_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_executable(snapllm_document_search_test
        ${CMAKE_SOURCE_DIR}/tests/document_search_test.cpp
        chat_pictures.cpp
        document_keys.cpp
        document_search.cpp
        document_store.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_document_search_test PRIVATE snapllm_server_security snapllm_encryption)
    add_executable(snapllm_batches_test
        ${CMAKE_SOURCE_DIR}/tests/batches_test.cpp
        batches.cpp
        document_keys.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_batches_test PRIVATE snapllm_server_security snapllm_encryption)
    add_executable(snapllm_audit_log_test
        ${CMAKE_SOURCE_DIR}/tests/audit_log_test.cpp
        audit_log.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_audit_log_test PRIVATE snapllm_server_security snapllm_encryption)
    add_executable(snapllm_answer_format_test
        ${CMAKE_SOURCE_DIR}/tests/answer_format_test.cpp
        answer_format.cpp
        tool_messages.cpp
        chat_pictures.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_answer_format_test PRIVATE llama snapllm_server_security)
    target_include_directories(snapllm_answer_format_test PRIVATE ${CMAKE_SOURCE_DIR}/external/llama.cpp/src)
    foreach(test answer_format audio_request audit_log batches chat_pictures client_address document_search draft embedding_request image_request inference_gate load_balancing mcp metrics model_routes ranking_request remote_address reply_parser scim responses_api tool_messages)
        target_include_directories(snapllm_${test}_test PRIVATE ${CMAKE_SOURCE_DIR}/external)
        target_compile_options(snapllm_${test}_test PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/W4>
            $<$<CXX_COMPILER_ID:MSVC>:/utf-8>  # For signs of other languages
            $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
        )
        add_test(NAME ${test} COMMAND snapllm_${test}_test)
    endforeach()

    add_executable(snapllm_backup_test
        ${CMAKE_SOURCE_DIR}/tests/backup_test.cpp
        access_control.cpp
        alert_rules.cpp
        guardrails.cpp
        backup.cpp
        audit_format.cpp
        audit_log.cpp
        trace_format.cpp
        document_keys.cpp
        load_balancing.cpp
        model_routes.cpp
        remote_address.cpp
        server_limits.cpp
        servers_file.cpp
        mcp.cpp
        tool_servers_file.cpp
        scim.cpp
        sign_on_rules.cpp
    )
    target_include_directories(snapllm_backup_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_BINARY_DIR}/generated
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_backup_test PRIVATE
        snapllm_server_security snapllm_encryption vendor::hash)
    if(NOT WIN32)
        target_link_libraries(snapllm_backup_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_backup_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    target_compile_definitions(snapllm_backup_test PRIVATE
        SNAPLLM_SAVED_DATA="${CMAKE_SOURCE_DIR}/tests/saved_data")
    add_test(NAME backup COMMAND snapllm_backup_test)

    add_executable(snapllm_sign_on_test
        ${CMAKE_SOURCE_DIR}/tests/sign_on_test.cpp
        access_control.cpp
        remote_address.cpp
        server_limits.cpp
        scim.cpp
        sign_on_rules.cpp
    )
    target_include_directories(snapllm_sign_on_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_sign_on_test PRIVATE
        snapllm_server_security snapllm_encryption vendor::hash)
    if(WIN32)
        target_link_libraries(snapllm_backup_test PRIVATE ws2_32)
        target_link_libraries(snapllm_sign_on_test PRIVATE ws2_32)
    else()
        target_link_libraries(snapllm_sign_on_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_sign_on_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME sign_on COMMAND snapllm_sign_on_test)

    add_executable(snapllm_alert_rules_test
        ${CMAKE_SOURCE_DIR}/tests/alert_rules_test.cpp
        alert_rules.cpp
        remote_address.cpp
        server_limits.cpp
    )
    target_include_directories(snapllm_alert_rules_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_alert_rules_test PRIVATE
        snapllm_server_security snapllm_encryption vendor::hash)
    if(WIN32)
        target_link_libraries(snapllm_alert_rules_test PRIVATE ws2_32)
    else()
        target_link_libraries(snapllm_alert_rules_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_alert_rules_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME alert_rules COMMAND snapllm_alert_rules_test)

    add_executable(snapllm_trace_format_test
        ${CMAKE_SOURCE_DIR}/tests/trace_format_test.cpp
        alert_rules.cpp
        trace_format.cpp
        remote_address.cpp
        server_limits.cpp
    )
    target_include_directories(snapllm_trace_format_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_trace_format_test PRIVATE
        snapllm_server_security snapllm_encryption vendor::hash)
    if(WIN32)
        target_link_libraries(snapllm_trace_format_test PRIVATE ws2_32)
    else()
        target_link_libraries(snapllm_trace_format_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_trace_format_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME trace_format COMMAND snapllm_trace_format_test)

    add_executable(snapllm_audit_format_test
        ${CMAKE_SOURCE_DIR}/tests/audit_format_test.cpp
        alert_rules.cpp
        audit_format.cpp
        audit_log.cpp
        trace_format.cpp
        remote_address.cpp
        server_limits.cpp
    )
    target_include_directories(snapllm_audit_format_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_audit_format_test PRIVATE
        snapllm_server_security snapllm_encryption vendor::hash)
    if(WIN32)
        target_link_libraries(snapllm_audit_format_test PRIVATE ws2_32)
    else()
        target_link_libraries(snapllm_audit_format_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_audit_format_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME audit_format COMMAND snapllm_audit_format_test)

    add_executable(snapllm_guardrails_test
        ${CMAKE_SOURCE_DIR}/tests/guardrails_test.cpp
        guardrails.cpp
    )
    target_include_directories(snapllm_guardrails_test PRIVATE ${CMAKE_SOURCE_DIR}/external)
    target_link_libraries(snapllm_guardrails_test PRIVATE snapllm_server_security)
    target_compile_options(snapllm_guardrails_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME guardrails COMMAND snapllm_guardrails_test)

    add_executable(snapllm_reply_cache_test
        ${CMAKE_SOURCE_DIR}/tests/reply_cache_test.cpp
        reply_cache.cpp
    )
    target_include_directories(snapllm_reply_cache_test PRIVATE
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/include
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/ggml/include
        ${CMAKE_SOURCE_DIR}/external/llama.cpp/vendor/hash/sha256
    )
    target_link_libraries(snapllm_reply_cache_test PRIVATE snapllm_server_security vendor::hash)
    if(NOT WIN32)
        target_link_libraries(snapllm_reply_cache_test PRIVATE pthread)
    endif()
    target_compile_options(snapllm_reply_cache_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME reply_cache COMMAND snapllm_reply_cache_test)

    add_executable(snapllm_context_persistence_test
        ${CMAKE_SOURCE_DIR}/tests/context_persistence_test.cpp
    )
    target_include_directories(snapllm_context_persistence_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(snapllm_context_persistence_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME context_persistence COMMAND snapllm_context_persistence_test)

    add_executable(snapllm_model_hub_test
        ${CMAKE_SOURCE_DIR}/tests/model_hub_test.cpp
        model_hub.cpp
        remote_address.cpp
    )
    target_include_directories(snapllm_model_hub_test PRIVATE ${CMAKE_SOURCE_DIR}/external)
    target_link_libraries(snapllm_model_hub_test PRIVATE snapllm_server_security)
    if(WIN32)
        target_link_libraries(snapllm_model_hub_test PRIVATE ws2_32)
    else()
        target_link_libraries(snapllm_model_hub_test PRIVATE pthread)
    endif()
    add_test(NAME model_hub COMMAND snapllm_model_hub_test)

    add_library(snapllm_test_nvml SHARED ${CMAKE_SOURCE_DIR}/tests/test_nvml.c)
    add_executable(snapllm_model_advice_test ${CMAKE_SOURCE_DIR}/tests/model_advice_test.cpp)
    target_link_libraries(snapllm_model_advice_test PRIVATE snapllm)
    add_dependencies(snapllm_model_advice_test snapllm_test_nvml)
    add_test(NAME model_advice COMMAND snapllm_model_advice_test $<TARGET_FILE:snapllm_test_nvml>)

    add_executable(snapllm_server_limits_test
        ${CMAKE_SOURCE_DIR}/tests/server_limits_test.cpp
        daemon_manager.cpp
        server_limits.cpp
    )
    target_link_libraries(snapllm_server_limits_test PRIVATE snapllm_server_security)
    target_include_directories(snapllm_server_limits_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/external
    )
    target_compile_options(snapllm_server_limits_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME server_limits COMMAND snapllm_server_limits_test)

    add_executable(snapllm_context_lifecycle_test
        ${CMAKE_SOURCE_DIR}/tests/context_lifecycle_test.cpp
    )
    target_link_libraries(snapllm_context_lifecycle_test PRIVATE snapllm)
    target_include_directories(snapllm_context_lifecycle_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(snapllm_context_lifecycle_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME context_lifecycle COMMAND snapllm_context_lifecycle_test)

    add_executable(snapllm_context_model_test
        ${CMAKE_SOURCE_DIR}/tests/context_model_test.cpp
    )
    target_link_libraries(snapllm_context_model_test PRIVATE snapllm)
    target_include_directories(snapllm_context_model_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(snapllm_context_model_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME context_model COMMAND snapllm_context_model_test)

    add_executable(snapllm_model_lifecycle_test
        ${CMAKE_SOURCE_DIR}/tests/model_lifecycle_test.cpp
    )
    # The lifecycle test exercises the bridge's fail-closed recovery hooks as
    # well as the header-only accounting helpers, so link the real library
    # instead of allowing stale unresolved declarations to pass configuration.
    target_link_libraries(snapllm_model_lifecycle_test PRIVATE snapllm)
    target_include_directories(snapllm_model_lifecycle_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(snapllm_model_lifecycle_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME model_lifecycle COMMAND snapllm_model_lifecycle_test)

    add_executable(snapllm_workspace_metadata_security_test
        ${CMAKE_SOURCE_DIR}/tests/workspace_metadata_security_test.cpp
        workspace_metadata.cpp
    )
    target_include_directories(snapllm_workspace_metadata_security_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/external/nlohmann
    )
    target_compile_definitions(
        snapllm_workspace_metadata_security_test
        PRIVATE SNAPLLM_WORKSPACE_TEST_HOOKS=1
    )
    target_compile_options(snapllm_workspace_metadata_security_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
    )
    add_test(NAME workspace_metadata_security COMMAND snapllm_workspace_metadata_security_test)

    add_executable(snapllm_request_router_test
        ${CMAKE_SOURCE_DIR}/tests/request_router_test.cpp
    )
    target_link_libraries(snapllm_request_router_test PRIVATE snapllm)
    target_include_directories(snapllm_request_router_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME request_router COMMAND snapllm_request_router_test)

    # Named keys, limits and usage through a real server; needs no model
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        foreach(part basics limits features servers)
            add_test(NAME access_http_${part} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tests/access_http_test.py $<TARGET_FILE:snapllm_cli> --part ${part})
            set_tests_properties(access_http_${part} PROPERTIES TIMEOUT 420)  # Each takes much less, also on small computers
        endforeach()
        # Both compute with a model on all cores. At the same time, their threads block each other
        # and each takes several times as long.
        set_tests_properties(access_http_basics context_model PROPERTIES RESOURCE_LOCK inference)
    endif()

    add_executable(snapllm_prefetch_engine_test
        ${CMAKE_SOURCE_DIR}/tests/prefetch_engine_test.cpp
    )
    target_link_libraries(snapllm_prefetch_engine_test PRIVATE snapllm)
    target_include_directories(snapllm_prefetch_engine_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME prefetch_engine COMMAND snapllm_prefetch_engine_test)

    add_executable(snapllm_benchmark_throughput
        ${CMAKE_SOURCE_DIR}/tests/benchmark_throughput.cpp
    )
    target_include_directories(snapllm_benchmark_throughput PRIVATE
        ${CMAKE_SOURCE_DIR}/external/cpp-httplib
    )

    add_executable(snapllm_benchmark_switching
        ${CMAKE_SOURCE_DIR}/tests/benchmark_switching.cpp
    )
    target_link_libraries(snapllm_benchmark_switching PRIVATE snapllm)
    target_include_directories(snapllm_benchmark_switching PRIVATE ${CMAKE_SOURCE_DIR}/include)
endif()

# =============================================================================
# Summary
# =============================================================================
message(STATUS "SnapLLM library sources: ${SNAPLLM_SOURCES}")
