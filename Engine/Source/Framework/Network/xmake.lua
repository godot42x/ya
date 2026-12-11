-- Network: the connection seam. One target; the socket library lives in a single TU.
--
-- No backend switch yet: Tcp is the only backend this build carries, so Network/NetBackends.h states that as a
-- constexpr fact and the Udp/WebSocket kinds report, via missingConnectionReason(), that no TU implements them.
-- A second backend arrives as a second .cpp in this file list; that is when hasConnection() becomes a build-time
-- macro (one per kind) instead of these constants.
target("ya-network")
    set_kind(ya_target_kind())
    ya_std_module("YA_NETWORK_API")
    add_includedirs("./0_include", { public = true })
    add_files("*.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-foundation-core", { public = true })
    -- asio is the host transport this channel already used, now owned by the module that names the capability
    -- instead of by the automation control plane. Private: no public header of this module includes it.
    add_packages("asio")
