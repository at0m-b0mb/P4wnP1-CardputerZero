/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * For ../../test-engine-link.sh. Asks the panel's own rule where the engine
 * is (service::engine_endpoint(), the call every screen makes), makes one
 * call there, and prints what happened on one line:
 *
 *   link=socket|legacy|refused ok=0|1 status=<http> label=[...] error=[...]
 *
 * argv[1] is the token file. Built with P4WNP1_DEV_OVERRIDES=0, as the device
 * is, it uses the device's fixed places and nothing in its environment.
 */

#include "../src/service/engine_endpoint.h"
#include "../src/service/rpc_client.h"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    const std::string token = argc > 1 ? argv[1] : "";
    const service::EngineEndpoint endpoint = service::engine_endpoint();
    service::RpcClient client(endpoint, token);
    client.set_timeout_ms(2000);
    const service::RpcResult r = client.call("GetWiFiState");

    const char* link = endpoint.link == service::EngineLink::Socket   ? "socket"
                       : endpoint.link == service::EngineLink::Legacy ? "legacy"
                                                                      : "refused";
    std::printf("link=%s ok=%d status=%ld label=[%s] error=[%s]\n", link, r.ok ? 1 : 0,
                r.http_status, service::endpoint_label(endpoint).c_str(), r.error.c_str());
    return 0;
}
