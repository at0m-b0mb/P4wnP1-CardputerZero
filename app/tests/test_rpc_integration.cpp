/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Drives the real client over a real socket against tests/fake_service.py.
 * The parse tests prove we read the shapes correctly; this proves we ask for
 * them correctly -- right method, right path, right bearer token -- and that
 * the two halves meet.
 *
 * argv[1] where the fake is, argv[2] token file, argv[3] a token file holding
 * the wrong token so the unauthorised path is exercised too.
 *
 * argv[1] is either a URL ("http://127.0.0.1:8099": the fake on a TCP port, as
 * an engine before 0.9.5 is reached) or "unix:/path/api.sock" (the fake on a
 * unix socket, as the engine's own socket is). Every case below runs the same
 * way over both. Over the socket there is one more section, "who is on the
 * other end", and argv[4] is then the URL of a fake on TCP: the listener the
 * panel must NOT talk to when a socket is expected, whose request count says
 * whether it did.
 */

#include "../src/service/engine_endpoint.h"
#include "../src/service/rpc_client.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <string>
#include <vector>
#include <cstdlib>
#include <chrono>

#include <arpa/inet.h>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-62s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

void skip(const char* what) {
    std::printf("    %-62s skip\n", what);
}

// How many POSTs a fake has been sent, authorised or not, and how many of
// them carried a token. `curl` is how to reach it ("curl -s", or with
// --unix-socket), `url` its base.
struct Posts {
    bool ok = false;
    long posts = 0;
    long with_authorization = 0;
    std::string host;
};

Posts posts_at(const std::string& curl, const std::string& url) {
    Posts out;
    const std::string cmd = curl + " --max-time 3 '" + url + "/__posts'";
    std::FILE* pipe = ::popen(cmd.c_str(), "r");
    if (!pipe) {
        return out;
    }
    std::string text;
    char buffer[512];
    std::size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
        text.append(buffer, got);
    }
    ::pclose(pipe);
    const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || !doc.contains("posts")) {
        return out;
    }
    out.ok = true;
    out.posts = doc.value("posts", 0L);
    out.with_authorization = doc.value("with_authorization", 0L);
    if (doc.contains("host") && doc["host"].is_string()) {
        out.host = doc["host"].get<std::string>();
    }
    return out;
}

bool same(const Posts& a, const Posts& b) {
    return a.ok && b.ok && a.posts == b.posts && a.with_authorization == b.with_authorization;
}

// A listening unix socket at `path`, or -1.
int listen_at(const std::string& path) {
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        return -1;
    }
    std::memcpy(addr.sun_path, path.c_str(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || ::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd, 8) != 0) {
        if (fd >= 0) {
            ::close(fd);
        }
        return -1;
    }
    return fd;
}

// Wait for one connection and count the bytes it sends before it closes.
long bytes_sent_to(int listener) {
    long got = 0;
    struct pollfd waiting = {listener, POLLIN, 0};
    if (::poll(&waiting, 1, 5000) <= 0) {
        return 0;  // nobody even connected
    }
    const int conn = ::accept(listener, nullptr, nullptr);
    if (conn < 0) {
        return 0;
    }
    struct pollfd reading = {conn, POLLIN, 0};
    while (::poll(&reading, 1, 700) > 0) {
        char buffer[4096];
        const ssize_t n = ::read(conn, buffer, sizeof(buffer));
        if (n <= 0) {
            break;
        }
        got += n;
    }
    ::close(conn);
    return got;
}

// The engine has its own socket, and the panel is told so by a file only root
// can write. These are the ways of getting the panel to talk to something
// else, and each must end with that something having been sent nothing.
//
//   sock        the fake's unix socket (it runs as this account)
//   unix_curl   how to reach that fake's counters
//   tcp         the URL of a second fake on a TCP port: "whatever holds 8000"
void test_who_is_on_the_other_end(const std::string& sock, const std::string& unix_curl,
                                  const std::string& tcp, const std::string& good) {
    std::printf("\n  who is on the other end\n");
    const std::string tcp_curl = "curl -s";
    const std::string local = "http://localhost";
    const uid_t me = ::getuid();
    const uid_t not_me = me == 0 ? 65534 : 0;

    const std::string marker = good + ".marker";
    { std::FILE* f = std::fopen(marker.c_str(), "w"); std::fputs("x\n", f); std::fclose(f); }
    const std::string no_marker = good + ".no-marker";
    std::remove(no_marker.c_str());

    {
        service::RpcClient client(service::resolve_endpoint(sock, marker, me, tcp), good);
        check(client.endpoint().link == service::EngineLink::Socket, "the engine's socket is chosen over the port");
        const Posts before = posts_at(tcp_curl, tcp);
        check(client.call("GetWiFiState").ok, "...and answers");
        const Posts at = posts_at(unix_curl, local);
        check(at.ok && at.host == "localhost", "...asked as Host: localhost, which the engine allows");
        check(same(before, posts_at(tcp_curl, tcp)), "...while the port was not asked");
    }

    // THE ATTACK. The engine is expected to be root; what is listening on
    // the socket is this account. On the device this is another program that
    // got a socket there somehow; here it is the fake, which runs as us.
    {
        const Posts unix_before = posts_at(unix_curl, local);
        const Posts tcp_before = posts_at(tcp_curl, tcp);
        check(unix_before.ok && tcp_before.ok, "(both listeners report what they were sent)");

        const service::EngineEndpoint endpoint = service::resolve_endpoint(sock, marker, not_me, tcp);
        check(endpoint.link == service::EngineLink::Refused, "a socket that is not the engine's is refused");
        check(!endpoint.why.empty(), "...with the reason in words");

        service::RpcClient client(endpoint, good);
        const service::RpcResult r = client.call("GetWiFiState");
        check(!r.ok && r.http_status == 0, "a call then fails without an answer");
        check(r.error == endpoint.why && !r.dropped, "...and reports that reason, not a dropped line");
        const service::StatusSnapshot s = client.fetch_status();
        check(!s.usb_ok && !s.net_ok && !s.wifi_ok && !s.jobs_ok, "a status read yields nothing");
        const service::ActionOutcome out = client.deploy_loadout("airgap");
        check(!out.ok && out.error.rfind("no service: ", 0) == 0, "an action says there is no service");
        check(!client.fetch_wifi_info().ok, "no network is offered to join");

        check(same(unix_before, posts_at(unix_curl, local)),
              "the listener on the socket was sent no request and no token");
        check(same(tcp_before, posts_at(tcp_curl, tcp)), "and neither was the one on the port");
    }
    {
        // The same, with the choice already made: a client told "the socket"
        // looks again for itself on every call.
        const Posts unix_before = posts_at(unix_curl, local);
        service::EngineEndpoint told;
        told.link = service::EngineLink::Socket;
        told.socket_path = sock;
        told.engine_uid = not_me;
        told.base_url = local;
        service::RpcClient client(told, good);
        const service::RpcResult r = client.call("GetWiFiState");
        check(!r.ok && !r.error.empty(), "a client handed a socket still checks it before each call");
        check(same(unix_before, posts_at(unix_curl, local)), "...and sends nothing when it fails");
    }

    // THE DOWNGRADE. The engine is down, so its socket is gone -- and that is
    // exactly when something else can be holding the port.
    {
        const Posts tcp_before = posts_at(tcp_curl, tcp);
        const std::string gone = sock + ".gone";
        const service::EngineEndpoint endpoint = service::resolve_endpoint(gone, marker, me, tcp);
        check(endpoint.link == service::EngineLink::Refused, "engine down, socket expected: the port is not used");
        service::RpcClient client(endpoint, good);
        const service::RpcResult r = client.call("GetWiFiState");
        check(!r.ok && r.error == "the engine is not running", "...and the call says the engine is not running");
        check(!client.reachable(), "...the service is not reachable");
        check(same(tcp_before, posts_at(tcp_curl, tcp)), "whatever holds the port was sent nothing");
    }

    // AN ENGINE FROM BEFORE THE SOCKET. No marker: the port, as it always was.
    {
        const Posts tcp_before = posts_at(tcp_curl, tcp);
        const service::EngineEndpoint endpoint =
            service::resolve_endpoint(sock + ".gone", no_marker, me, tcp);
        check(endpoint.link == service::EngineLink::Legacy, "no marker: an old engine is reached on its port");
        check(service::endpoint_label(endpoint).find("not verified") != std::string::npos,
              "...and the label says nothing was checked");
        service::RpcClient client(endpoint, good);
        check(client.reachable(), "...and it answers");
        const Posts tcp_after = posts_at(tcp_curl, tcp);
        check(tcp_after.ok && tcp_after.posts == tcp_before.posts + 1 &&
                  tcp_after.with_authorization == tcp_before.with_authorization + 1,
              "...having been sent that one call");
    }

    // A CLIENT THAT OUTLIVES THE ENGINE. Chosen while the socket was there;
    // used after it went. It must not turn to the port.
    {
        char tmpl[] = "/tmp/p4rpc.XXXXXX";
        const char* made = ::mkdtemp(tmpl);
        const std::string base = made ? made : "";
        const std::string dir = base + "/engine";
        const std::string mine = dir + "/api.sock";
        ::mkdir(dir.c_str(), 0755);
        ::chmod(dir.c_str(), 0755);
        int listener = listen_at(mine);
        const service::EngineEndpoint endpoint = service::resolve_endpoint(mine, marker, me, tcp);
        check(listener >= 0 && endpoint.link == service::EngineLink::Socket, "(a socket of our own is chosen)");
        service::RpcClient client(endpoint, good);
        client.set_timeout_ms(1500);

        const Posts tcp_before = posts_at(tcp_curl, tcp);
        ::close(listener);
        listener = -1;
        const service::RpcResult dead = client.call("GetWiFiState");
        check(!dead.ok && dead.error == "the engine is not listening" && !dead.dropped,
              "a socket nobody listens on: the engine is not listening");
        ::unlink(mine.c_str());
        const service::RpcResult gone = client.call("GetWiFiState");
        check(!gone.ok && gone.error == "the engine is not running", "the socket gone: the engine is not running");
        check(same(tcp_before, posts_at(tcp_curl, tcp)), "neither time was the port asked instead");
        ::rmdir(dir.c_str());
        ::rmdir(base.c_str());
    }

    // WHAT ONLY THE KERNEL CAN SEE. Every file is root's, and the program
    // listening behind them is not. It takes root to arrange, and so a second
    // account to test: the Debian container runs this.
    if (me != 0) {
        skip("another account listening behind root's files (run as root)");
    }
    else {
        char tmpl[] = "/tmp/p4rpc.XXXXXX";
        const char* made = ::mkdtemp(tmpl);
        const std::string base = made ? made : "";
        const std::string dir = base + "/engine";
        const std::string theirs = base + "/theirs";
        const std::string mine = dir + "/api.sock";
        ::chmod(base.c_str(), 0755);
        ::mkdir(dir.c_str(), 0755);
        ::chmod(dir.c_str(), 0755);
        ::mkdir(theirs.c_str(), 0755);
        const bool given = ::chown(theirs.c_str(), not_me, not_me) == 0;
        int ready[2] = {-1, -1};
        const bool piped = ::pipe(ready) == 0;
        const pid_t child = piped ? ::fork() : -1;
        if (child == 0) {
            if (::setgid(not_me) != 0 || ::setuid(not_me) != 0) {
                ::_exit(3);
            }
            const int fd = listen_at(theirs + "/api.sock");
            if (fd < 0) {
                ::_exit(4);
            }
            (void)!::write(ready[1], "r", 1);
            ::_exit(bytes_sent_to(fd) == 0 ? 0 : 5);
        }
        char byte = 0;
        const bool up = child > 0 && ::read(ready[0], &byte, 1) == 1;
        const bool moved = ::rename((theirs + "/api.sock").c_str(), mine.c_str()) == 0 &&
                           ::chown(mine.c_str(), 0, 0) == 0;
        check(given && up && moved, "(another account's listener is put behind root's files)");

        const service::EngineEndpoint endpoint = service::resolve_endpoint(mine, marker, 0, tcp);
        check(endpoint.link == service::EngineLink::Socket, "on disk it is the engine's socket");
        const Posts tcp_before = posts_at(tcp_curl, tcp);
        service::RpcClient client(endpoint, good);
        const service::RpcResult r = client.call("GetWiFiState");
        check(!r.ok && r.error.find("another account") != std::string::npos && !r.dropped,
              "the call is refused: the system says who is listening");
        int status = 0;
        if (child > 0) {
            ::waitpid(child, &status, 0);
        }
        check(child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "...and that listener was sent not one byte");
        check(same(tcp_before, posts_at(tcp_curl, tcp)), "...nor was the port asked instead");
        const std::string cleanup = "rm -rf '" + base + "'";
        if (std::system(cleanup.c_str()) != 0) {
            std::fprintf(stderr, "could not remove %s\n", base.c_str());
        }
    }

    std::remove(marker.c_str());
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr,
                     "usage: %s <base-url | unix:/path/api.sock> <good-token-file> <bad-token-file> "
                     "[<url of a fake on TCP>]\n",
                     argv[0]);
        return 2;
    }
    const std::string target = argv[1];
    const std::string good = argv[2];
    const std::string bad = argv[3];

    // Over the socket the fake runs as this account, so this account is who
    // the engine is expected to be. On the device that is root, and fixed.
    const std::string unix_scheme = "unix:";
    const bool over_socket = target.compare(0, unix_scheme.size(), unix_scheme) == 0;
    const std::string sock = over_socket ? target.substr(unix_scheme.size()) : std::string();
    // `base` and `curl` are how THIS FILE reaches the fake's own counters and
    // switches (/__acted, /__refuse_method/...); the client under test is
    // given `engine`.
    const std::string base = over_socket ? std::string("http://localhost") : target;
    const std::string curl = over_socket ? "curl -s --unix-socket '" + sock + "'" : std::string("curl -s");
    service::EngineEndpoint engine;
    if (over_socket) {
        engine = service::resolve_endpoint(sock, "", ::getuid(), "");
        if (engine.link != service::EngineLink::Socket) {
            std::printf("the fake's socket at %s did not pass the checks: %s\n", sock.c_str(),
                        engine.why.empty() ? "no socket there" : engine.why.c_str());
            return 1;
        }
    }
    else {
        engine.link = service::EngineLink::Legacy;
        engine.base_url = base;
    }

    std::printf("RPC client against the fake service, %s\n\n  reachability\n",
                over_socket ? "over its unix socket" : "on a TCP port");
    {
        service::RpcClient client(engine, good);
        check(client.reachable(), "the service answers with a valid token");
    }
    {
        service::RpcClient client(engine, bad);
        const service::RpcResult r = client.call("GetDeployedGadgetSetting");
        check(!r.ok, "a wrong token is refused");
        check(r.http_status == 401, "...with 401, so it is distinguishable from being down");
        check(r.error.empty(), "...and is not reported as a transport failure");
    }
    {
        // Nothing is listening on this port. A service that is down and a
        // service that says no are different states and the screen says so.
        service::RpcClient client("http://127.0.0.1:1", good);
        client.set_timeout_ms(1500);
        const service::RpcResult r = client.call("GetDeployedGadgetSetting");
        check(!r.ok, "a service that is not running fails");
        check(!r.error.empty(), "...as a transport error, not an HTTP status");
        check(r.http_status == 0, "...with no status, because nothing answered");
    }

    std::printf("\n  a full status read\n");
    {
        service::RpcClient client(engine, good);
        const service::StatusSnapshot s = client.fetch_status();

        check(s.usb_ok, "USB answered");
        check(s.usb_composed, "...and reports a composed gadget");
        check(service::usb_summary(s) == "Keyboard, RNDIS net", "...listing keyboard and RNDIS");

        check(s.net_ok && s.interfaces.size() == 2, "two interfaces came back");
        check(service::interface_ip(s, "usbeth") == "172.16.0.1", "usbeth has its address");
        check(service::interface_ip(s, "wlan0") == "172.24.0.1", "wlan0 has its address");

        check(s.wifi_ok && s.wifi == "AP_UP P4wnP1", "wifi state is read");
        check(s.reflexes_ok && s.reflexes == 3 && s.reflexes_armed == 2, "three reflexes, two armed");
        check(s.jobs_ok && s.jobs_running == 2, "two jobs running");
    }

    {
        // An engine that accepts the connection and never answers. Each of
        // the five reads would wait out the full timeout in turn; the first
        // transport failure must end the snapshot instead.
        const int hang = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        socklen_t len = sizeof addr;
        const bool listening =
            hang >= 0 && ::bind(hang, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 &&
            ::listen(hang, 8) == 0 &&
            ::getsockname(hang, reinterpret_cast<sockaddr*>(&addr), &len) == 0;
        check(listening, "a service that never answers can be stood up");
        if (listening) {
            service::RpcClient client("http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)), good);
            client.set_timeout_ms(400);
            const auto t0 = std::chrono::steady_clock::now();
            const service::StatusSnapshot s = client.fetch_status();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0).count();
            check(!s.usb_ok && !s.wifi_ok, "a silent service yields no readings");
            check(ms < 1200, "...after ONE timeout, not five in a row");
        }
        if (hang >= 0) {
            ::close(hang);
        }
    }

    std::printf("\n  an unknown method\n");
    {
        service::RpcClient client(engine, good);
        const service::RpcResult r = client.call("NoSuchMethod");
        check(!r.ok && r.http_status == 404, "is a 404, not a crash");
    }

    std::printf("\n  deploying a composition\n");
    {
        service::RpcClient client(engine, good);
        const service::DeployOutcome out =
            client.deploy_gadget({"use_HID_KEYBOARD", "use_UMS"});
        check(out.ok, "the deploy is accepted");

        const nlohmann::json sent = nlohmann::json::parse(out.sent_body, nullptr, false);
        check(!sent.is_discarded() && sent.is_object(), "...and what we sent is readable");

        // Read-modify-write: fields we never touched must survive.
        check(sent.value("vid", "") == "0x1d6b", "vendor id is preserved, not rebuilt");
        check(sent.value("serial", "") == "deadbeef1337", "serial is preserved");
        check(sent.value("product", "") == "P4wnP1 A.L.O.A.", "product name is preserved");

        // The one the upstream comment was written in blood about.
        check(sent.value("enabled", false), "enabled is FORCED true, though the read said false");

        // Exactly what was ticked, nothing carried over.
        check(sent.value("use_HID_KEYBOARD", false), "a ticked function is on");
        check(sent.value("use_UMS", false), "the other ticked function is on");
        check(!sent.value("use_RNDIS", true),
              "a function that was on before but not ticked is explicitly off");
        check(!sent.value("use_HID_MOUSE", true), "an untouched function stays off");
    }

    std::printf("\n  the mass-storage disk\n");
    {
        service::RpcClient client(engine, good);
        const service::Listing flash = client.list_ums_images(false);
        const service::Listing cds = client.list_ums_images(true);
        check(flash.ok && flash.items.size() == 2, "flash-drive images are listed");
        check(cds.ok && cds.items.size() == 1 && cds.items[0] == "boot.iso",
              "...and CD-ROM images separately");

        service::UmsDisk now;
        check(client.deployed_ums(now) && now.file == "old.bin" && !now.cdrom,
              "the deployed disk is read back");

        // A chosen disk is WRITTEN, as a bare name with its kind.
        const service::UmsDisk iso{"boot.iso", true};
        service::DeployOutcome out = client.deploy_gadget({"use_UMS"}, &iso);
        nlohmann::json sent = nlohmann::json::parse(out.sent_body, nullptr, false);
        check(out.ok && sent["ums_settings"]["file"] == "boot.iso" &&
                  sent["ums_settings"]["cdrom"] == true,
              "a chosen CD-ROM image goes out with the deploy");

        // Without mass storage ticked the disk is not touched.
        out = client.deploy_gadget({"use_HID_KEYBOARD"}, &iso);
        sent = nlohmann::json::parse(out.sent_body, nullptr, false);
        check(out.ok && sent["ums_settings"]["file"] == "old.bin",
              "...and is left alone when mass storage is not ticked");

        // No choice: carried, like every other field.
        out = client.deploy_gadget({"use_UMS"});
        sent = nlohmann::json::parse(out.sent_body, nullptr, false);
        check(out.ok && sent["ums_settings"]["file"] == "old.bin",
              "...and carried when the page made no choice");
    }

    std::printf("\n  a deploy the service refuses\n");
    {
        // Ask the fake service to refuse the next one the way the real service
        // refuses an over-budget composition.
        const std::string cmd = curl + " -o /dev/null '" + base +
                          "/__refuse/Gadget%20Settings%20consume%208%20out%20of%207%20available%20USB%20Endpoints'";
        if (std::system(cmd.c_str()) != 0) {
            check(false, "could not arm the refusal");
        }

        service::RpcClient client(engine, good);
        const service::DeployOutcome out = client.deploy_gadget({"use_HID_KEYBOARD"});
        check(!out.ok, "a refused deploy is reported as failed");
        check(out.error.find("8 out of 7") != std::string::npos,
              "...in the service's own words, not ours");
    }

    std::printf("\n  payloads\n");
    {
        service::RpcClient client(engine, good);
        const std::vector<std::string> names = client.list_payloads();
        check(names.size() == 5, "five stored payloads are listed");
        check(!names.empty() && names[0] == "hello.js", "...by bare name, as the service sends them");
    }
    {
        service::RpcClient client(engine, good);
        const service::RunOutcome out = client.run_payload("win_recon.js");
        check(out.ok, "a payload starts");
        check(out.job_id == 42, "...and its job id comes back");
        // The trap: a bare name is refused by the device. We must have joined.
        check(out.sent_path == "/usr/local/P4wnP1/HIDScripts/win_recon.js",
              "...having been sent as an ABSOLUTE path, not the bare name");
    }
    {
        // Prove the fake service would have refused a bare name, so the check
        // above is testing something real rather than agreeing with itself.
        service::RpcClient client(engine, good);
        const service::RpcResult r =
            client.call("HIDRunScriptJob", R"({"scriptPath":"win_recon.js","timeoutSeconds":0})");
        check(!r.ok && r.http_status == 400, "a bare name really is refused");
        check(r.body.find("must be absolute") != std::string::npos,
              "...with the device's own wording");
    }
    {
        service::RpcClient client(engine, good);
        check(client.cancel_all_jobs(), "running jobs can be cancelled");
    }

    std::printf("\n  loadouts\n");
    {
        service::RpcClient client(engine, good);
        const service::Listing l = client.list_loadouts();
        check(l.ok, "the loadout shelf answers");
        check(l.items.size() == 3, "...with three stored loadouts");
        check(!l.items.empty() && l.items[0] == "office-rig", "...named as the service names them");
    }
    {
        service::RpcClient client(engine, good);
        const service::Listing s0 = client.startup_loadout();
        check(s0.ok && s0.items.size() == 1 && s0.items[0] == "airgap",
              "the startup loadout is read");
    }
    {
        service::RpcClient client(engine, good);
        const service::ActionOutcome out = client.deploy_loadout("office-rig");
        check(out.ok, "a loadout deploys");

        // Prove the NAME travelled, not just that a 200 came back. A deploy
        // that silently applied the wrong bundle would otherwise pass.
        const std::string cmd = curl + " '" + base + "/__acted' -o /tmp/.acted.json";
        check(std::system(cmd.c_str()) == 0, "...and the service recorded the call");
        std::FILE* f = std::fopen("/tmp/.acted.json", "rb");
        std::string body;
        if (f) {
            char buf[4096];
            const std::size_t n = std::fread(buf, 1, sizeof(buf), f);
            body.assign(buf, n);
            std::fclose(f);
        }
        check(body.find("DeployStoredMasterTemplate") != std::string::npos,
              "...by the right method");
        check(body.find("office-rig") != std::string::npos,
              "...carrying the name that was selected");
    }
    {
        service::RpcClient client(engine, good);
        check(client.set_startup_loadout("demo-bench").ok, "the startup loadout can be set");
        check(client.delete_loadout("demo-bench").ok, "a loadout can be deleted");
    }
    {
        // "Boot default" on: the startup loadout is CLEARED, which has to
        // reach the service as an empty name. set_startup_loadout("") is
        // refused locally, and that refusal was the toggle's whole bug.
        service::RpcClient client(engine, good);
        check(!client.set_startup_loadout("").ok, "an empty name is still refused by the setter");
        check(client.clear_startup_loadout().ok, "...while clearing the startup loadout works");
        const std::string cmd = curl + " '" + base + "/__acted' -o /tmp/.acted2.json";
        check(std::system(cmd.c_str()) == 0, "...and the service recorded it");
        std::FILE* f = std::fopen("/tmp/.acted2.json", "rb");
        std::string body;
        if (f) {
            char buf[8192];
            const std::size_t n = std::fread(buf, 1, sizeof(buf), f);
            body.assign(buf, n);
            std::fclose(f);
        }
        check(body.find("\"method\": \"SetStartupMasterTemplate\", \"msg\": \"\"") != std::string::npos,
              "...as SetStartupMasterTemplate with an empty name");
    }
    {
        // An empty selection must never reach the wire: {"msg":""} would ask
        // the service to deploy a loadout with no name.
        service::RpcClient client(engine, good);
        const service::ActionOutcome out = client.deploy_loadout("");
        check(!out.ok, "deploying nothing is refused locally");
        check(out.error == "nothing selected", "...and said plainly");
    }
    {
        service::RpcClient client(engine, good);
        const std::string cmd = curl + " -o /dev/null '" + base +
                                "/__refuse_method/DeployStoredMasterTemplate/no%20such%20template'";
        check(std::system(cmd.c_str()) == 0, "a refusal can be armed");
        const service::ActionOutcome out = client.deploy_loadout("ghost");
        check(!out.ok, "a refused loadout is reported as failed");
        check(out.error == "no such template", "...in the service's own words, not ours");
    }

    std::printf("\n  bluetooth\n");
    {
        service::RpcClient client(engine, good);
        const auto bt = client.fetch_bluetooth_info();
        check(bt.ok, "the controller answers");
        check(bt.address_hex == "B8:27:EB:FF:12:34", "...and its base64 address reads as AA:BB:CC:DD:EE:FF");
        check(service::bluetooth_address_text("uCfr_xI0") == "B8:27:EB:FF:12:34",
              "the URL-safe alphabet decodes too");
        check(service::bluetooth_address_text("uCfr/xI0==") == "B8:27:EB:FF:12:34",
              "...and stray padding is tolerated");
        check(service::bluetooth_address_text("AQID") == "AQID",
              "three bytes are not an address: shown as they came");
        check(service::bluetooth_address_text("not base64!") == "not base64!",
              "undecodable text is shown as it came");
    }

    std::printf("\n  jobs\n");
    {
        service::RpcClient client(engine, good);
        const service::JobIds j = client.running_job_ids();
        check(j.ok, "the running-job list answers");
        check(j.ids.size() == 2, "...with both running jobs");
        check(!j.ids.empty() && j.ids[0] == 7, "...by id");
    }
    {
        service::RpcClient client(engine, good);
        check(client.job_label(7) == "quiet recon of the host",
              "a job is labelled from its source comment");
        // Job 9's source has no comment header, so the label falls back to
        // its first line of code rather than to a name we made up.
        check(client.job_label(9) == "layout('us');",
              "a job with no comment labels by its first line");
        check(client.job_label(999).empty(),
              "an unknown job has no label at all");
    }

    std::printf("\n  the device itself\n");
    {
        service::RpcClient client(engine, good);
        check(client.set_led_blink(3).ok, "the LED can be blinked");
    }
    {
        service::RpcClient client(engine, good);
        const std::string cmd = curl + " -o /dev/null '" + base +
                                "/__refuse_method/Reboot/not%20now';";
        check(std::system(cmd.c_str()) == 0, "a refusal can be armed");
        const service::ActionOutcome out = client.reboot();
        check(!out.ok && out.error == "not now", "a refused reboot says why");
    }
    {
        // Nothing answering at all must read differently from a refusal.
        service::RpcClient dead("http://127.0.0.1:1", good);
        dead.set_timeout_ms(800);
        const service::ActionOutcome out = dead.reboot();
        check(!out.ok, "a reboot with no service fails");
        check(out.error.rfind("no service", 0) == 0,
              "...and says NO SERVICE, not that the device refused");
        check(!out.unconfirmed, "...and is not taken as done");
    }
    {
        // The device report (0.9.7): the engine took Shutdown and closed its
        // servers without answering; the panel said "no service: Empty reply
        // from server" while the device halted underneath it.
        service::RpcClient client(engine, good);
        const std::string arm = curl + " -o /dev/null '" + base + "/__drop_method/Shutdown';";
        check(std::system(arm.c_str()) == 0, "a dropped line can be armed");
        const service::RpcResult raw = client.call("Shutdown");
        check(!raw.ok && !raw.error.empty() && raw.dropped,
              "control: the raw call fails, marked as dropped mid-call");
        check(std::system(arm.c_str()) == 0, "...armed again");
        const service::ActionOutcome out = client.shutdown();
        check(out.ok && out.unconfirmed, "a shutdown whose line drops is taken as done");
        check(out.error.empty(), "...with no error to show");
    }
    {
        service::RpcClient client(engine, good);
        const std::string arm = curl + " -o /dev/null '" + base + "/__drop_method/Reboot';";
        check(std::system(arm.c_str()) == 0, "a dropped reboot can be armed");
        const service::ActionOutcome out = client.reboot();
        check(out.ok && out.unconfirmed, "a reboot whose line drops is taken as done too");
    }
    {
        service::RpcClient client(engine, good);
        const service::ActionOutcome out = client.shutdown();
        check(out.ok && !out.unconfirmed, "an answered shutdown is ok and confirmed");
        const std::string cmd = curl + " -o /dev/null '" + base +
                                "/__refuse_method/Shutdown/not%20now';";
        check(std::system(cmd.c_str()) == 0, "a shutdown refusal can be armed");
        const service::ActionOutcome refused = client.shutdown();
        check(!refused.ok && !refused.unconfirmed && refused.error == "not now",
              "a refused shutdown is still an error, and says why");
    }
    {
        // The other calls are not affected: a dropped line on an ordinary
        // read stays a failure.
        service::RpcClient client(engine, good);
        const std::string arm = curl + " -o /dev/null '" + base + "/__drop_method/GetWiFiState';";
        check(std::system(arm.c_str()) == 0, "a dropped read can be armed");
        const service::StatusSnapshot snap = client.fetch_status();
        check(!snap.wifi_ok, "a dropped read is still a failed read");
    }

    std::printf("\n  a hostile answer is bounded before it reaches a screen\n");
    const auto arm_hostile = [&](const char* method) {
        const std::string cmd = curl + " -o /dev/null '" + base + "/__hostile_method/" + method + "'";
        return std::system(cmd.c_str()) == 0;
    };
    {
        // Whatever answers on the engine's port can send names; a name is
        // also what the panel sends back as the script to RUN.
        service::RpcClient client(engine, good);
        check(arm_hostile("ListStoredHIDScripts"), "(hostile payload names armed)");
        const std::vector<std::string> names = client.list_payloads();
        check(names.size() == 2 && names[0] == "good.js" && names[1] == "also-good.js",
              "only names that can be a stored script are listed");
        bool no_path = true;
        for (const auto& n : names) no_path = no_path && n.find('/') == std::string::npos && n.size() <= 255;
        check(no_path, "...none with a path in it, none longer than a file name");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("ListStoredMasterTemplate"), "(hostile loadout names armed)");
        const service::Listing l = client.list_loadouts();
        check(l.ok && l.items.size() == 2 && l.items[0] == "kept" && l.items[1].size() == 255,
              "over-long loadout names are left out, the rest kept whole");
        check(arm_hostile("GetStartupMasterTemplate"), "(hostile startup name armed)");
        check(!client.startup_loadout().ok, "an over-long startup name is unreadable, not 'none'");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("GetWiFiState"), "(hostile Wi-Fi state armed)");
        const service::RpcClient::WifiInfo w = client.fetch_wifi_info();
        check(w.ok && w.current_mode.size() <= 32 && w.current_ssid.size() <= 64,
              "the live mode and SSID are cut to what a screen can show");
        check(w.ap_ssid.empty() && w.ap_psk.empty(),
              "an SSID or key too long to be one is not offered as the join QR");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("GetBluetoothControllerInformation"), "(hostile Bluetooth info armed)");
        const service::RpcClient::BluetoothInfo b = client.fetch_bluetooth_info();
        check(b.ok && b.name.size() <= 256 && b.address_hex.size() <= 32,
              "a Bluetooth name and address are cut too");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("GetDeployedGadgetSetting"), "(hostile gadget setting armed)");
        std::vector<std::string> on;
        check(client.deployed_functions(on) && on.size() <= 64, "at most 64 functions are read as on");
        bool short_keys = true;
        for (const auto& k : on) short_keys = short_keys && k.size() <= 64;
        check(short_keys, "...and none with a key longer than a real one");
        check(arm_hostile("GetDeployedGadgetSetting"), "(armed again)");
        service::UmsDisk disk;
        check(client.deployed_ums(disk) && disk.file.empty(), "an image name too long to be one is not carried");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("GetDeployedTriggerActionSet"), "(hostile trigger set armed)");
        const service::RpcClient::DeployedTAS tas = client.fetch_deployed_trigger_action_set();
        check(tas.ok && tas.name.empty(), "a trigger-set name too long to be one is not shown as one");
    }
    {
        service::RpcClient client(engine, good);
        check(arm_hostile("DeployStoredMasterTemplate"), "(a 70,000-character refusal armed)");
        const service::ActionOutcome out = client.deploy_loadout("kept");
        check(!out.ok && out.error.size() <= 256 && out.error.size() > 3 &&
                  out.error.substr(out.error.size() - 3) == "...",
              "a refusal's words are cut, and marked as cut");
    }
    {
        // The token file's contents go into a request header. A line break in
        // it would start a second header of the file's choosing.
        const std::string split = good + ".split";
        { std::FILE* f = std::fopen(split.c_str(), "w"); std::fputs("abc\r\nX-Planted: 1", f); std::fclose(f); }
        service::RpcClient client(engine, split);
        check(!client.reachable(), "a token with a line break in it is not used");
        const std::string cmd = curl + " '" + base + "/__header_names' | grep -qi 'x-planted'";
        check(std::system(cmd.c_str()) != 0, "...and nothing it carried became a header");
        std::remove(split.c_str());

        const std::string huge = good + ".huge";
        { std::FILE* f = std::fopen(huge.c_str(), "w"); for (int i = 0; i < 100000; ++i) std::fputc('t', f); std::fclose(f); }
        service::RpcClient big(engine, huge);
        check(!big.reachable(), "a token file far too long to be a token is not used");
        const std::string seen = curl + " '" + base + "/__header_names' | grep -qi 'authorization'";
        check(std::system(seen.c_str()) != 0, "...and is not sent");
        std::remove(huge.c_str());
    }

    if (over_socket) {
        if (argc > 4) {
            test_who_is_on_the_other_end(sock, curl, argv[4], good);
        }
        else {
            std::printf("\n  who is on the other end\n");
            check(false, "needs the URL of a fake on TCP as the fourth argument");
        }
    }

    std::printf("\n%s\n", failures == 0 ? "ALL RPC CHECKS PASS" : "RPC FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
