# Optional until every builder carries the pinned OpenSSL/curl pair. Stock RPCN
# remains available with a system TLS backend that cannot negotiate our ALPN.
find_package(OpenSSL QUIET)
function(tb_enable_rpcn_relay target)
    if(OpenSSL_FOUND)
        target_sources(${target} PRIVATE "${PORT_ROOT}/rpcn/relay_wire.cpp" "${PORT_ROOT}/rpcn/relay_transport.cpp" "${PORT_ROOT}/rpcn/relay_wss.cpp" "${PORT_ROOT}/rpcn/peer_queue.cpp")
        target_compile_definitions(${target} PRIVATE TB_RPCN_RELAY_OPENSSL)
        target_link_libraries(${target} PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    endif()
endfunction()
