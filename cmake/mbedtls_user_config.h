/* Additions to Mbed TLS's default configuration for NetMike (appended via MBEDTLS_USER_CONFIG_FILE). */

/* libdatachannel's DTLS transport always negotiates the DTLS-SRTP extension. */
#define MBEDTLS_SSL_DTLS_SRTP

/* libdatachannel uses Mbed TLS from several threads. */
#define MBEDTLS_THREADING_C
#if !defined(_WIN32)
#define MBEDTLS_THREADING_PTHREAD
#endif
