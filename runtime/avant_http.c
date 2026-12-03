/* Avant HTTP and WebSocket runtime.
 *
 * Organized into focused modules under runtime/http/ and compiled as a single
 * translation unit so hot-path helpers inline without cross-TU overhead and
 * tests/fuzz/http/seam.c can test internal parsers directly.
 */
#include "http/http_wire.c"
#include "http/http_server_core.c"
#include "http/ws_server.c"
#include "http/http_server.c"
#include "http/http_loop.c"
#include "http/ws_client.c"
#include "http/http_client.c"
