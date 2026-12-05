/* mbedTLS user configuration for Apogee (59a), appended to the library's
 * default mbedtls_config.h through MBEDTLS_USER_CONFIG_FILE
 * (cmake/ApogeeDependencies.cmake).
 *
 * The socket module is compiled out. Its net_sockets.c calls listen() and
 * accept(), and `apogee serve`'s listener (httpserver/serve.cpp) is the one
 * object in the whole link that may reference either -- the rule
 * `cli.no_listen_symbols` enforces over every library the binary links. httplib's
 * mbedTLS backend wires its own send and receive callbacks
 * (mbedtls_ssl_set_bio), so nothing needs this module. Never allow-list it:
 * a library's own socket helpers are compiled out. */
#undef MBEDTLS_NET_C
