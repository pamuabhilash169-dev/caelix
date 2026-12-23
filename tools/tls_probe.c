/* Build probe: compiles only if OpenSSL development files are installed. */
#include <openssl/ssl.h>
#include <openssl/err.h>
int main(void) { return TLS_client_method() ? 0 : 1; }
