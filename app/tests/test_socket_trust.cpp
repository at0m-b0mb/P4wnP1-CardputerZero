/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * How the panel tells the engine from something that only answers like it:
 * the socket checks (socket_trust.h) and the rule built on them
 * (engine_endpoint.h).
 *
 * Run as an ordinary user this covers everything that does not need a second
 * account. Run as root (the Debian container) it adds the cases that do: a
 * folder, a socket or a listener that belongs to somebody else.
 *
 * "device" as the first argument runs one check, for a binary built with
 * P4WNP1_DEV_OVERRIDES=0: the environment must move nothing.
 */

#include "../src/service/engine_endpoint.h"
#include "../src/service/socket_trust.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using service::EngineLink;

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-66s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

const uid_t kOther = 65534;  // "nobody": the second account, when we are root

// A short, private place: a socket path has ~100 bytes to live in.
std::string fresh_base() {
    char tmpl[] = "/tmp/p4st.XXXXXX";
    const char* made = ::mkdtemp(tmpl);
    if (!made) {
        std::perror("mkdtemp");
        std::exit(2);
    }
    return made;
}

void mkdir_p(const std::string& path, mode_t mode) {
    ::mkdir(path.c_str(), 0700);
    ::chmod(path.c_str(), mode);  // exactly this, whatever the umask
}

// A listening unix socket at path. The descriptor is returned so the caller
// decides how long somebody is listening.
int listen_at(const std::string& path) {
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || ::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd, 8) != 0) {
        std::perror("listen_at");
        std::exit(2);
    }
    return fd;
}

// base/engine/api.sock with somebody listening: the tree as the engine makes it.
struct Tree {
    std::string base, dir, sock;
    int listener = -1;
    Tree() {
        base = fresh_base();
        dir = base + "/engine";
        sock = dir + "/api.sock";
        ::chmod(base.c_str(), 0755);
        mkdir_p(dir, 0755);
        listener = listen_at(sock);
    }
    ~Tree() {
        if (listener >= 0) {
            ::close(listener);
        }
        const std::string cmd = "rm -rf '" + base + "'";
        if (std::system(cmd.c_str()) != 0) {
            std::fprintf(stderr, "could not remove %s\n", base.c_str());
        }
    }
};

bool refused_present(const service::SocketTrust& t) {
    return !t.ok && t.present && !t.why.empty();
}

void test_path_checks(uid_t me) {
    std::printf("\n  the checks made before connecting\n");
    {
        Tree t;
        const auto r = service::verify_engine_socket(t.sock, me);
        check(r.ok && r.present, "the engine's own tree is accepted");
    }
    {
        Tree t;
        ::unlink(t.sock.c_str());
        const auto r = service::verify_engine_socket(t.sock, me);
        check(!r.ok && !r.present, "no socket: not trusted, and reported as absent");
    }
    {
        Tree t;
        ::chmod(t.dir.c_str(), 0775);
        check(refused_present(service::verify_engine_socket(t.sock, me)),
              "a folder its group can write is refused");
        ::chmod(t.dir.c_str(), 0757);
        check(refused_present(service::verify_engine_socket(t.sock, me)),
              "a folder anyone can write is refused");
        ::chmod(t.dir.c_str(), 01777);
        check(refused_present(service::verify_engine_socket(t.sock, me)),
              "...sticky or not");
        ::chmod(t.dir.c_str(), 0755);
        check(service::verify_engine_socket(t.sock, me).ok, "control: tightened again, it is accepted");
    }
    {
        // The folder is a link to a perfectly good tree. Followed, it would pass.
        Tree real;
        const std::string base = fresh_base();
        ::chmod(base.c_str(), 0755);
        const std::string link = base + "/engine";
        check(::symlink(real.dir.c_str(), link.c_str()) == 0, "(a link to a good folder is in place)");
        check(refused_present(service::verify_engine_socket(link + "/api.sock", me)),
              "a folder that is a link is refused, wherever it leads");
        ::unlink(link.c_str());
        ::rmdir(base.c_str());
    }
    {
        // The socket is a link to a real, listening socket elsewhere.
        Tree real, t;
        ::unlink(t.sock.c_str());
        check(::symlink(real.sock.c_str(), t.sock.c_str()) == 0, "(a link to a real socket is in place)");
        check(refused_present(service::verify_engine_socket(t.sock, me)),
              "a socket that is a link is refused, wherever it leads");
    }
    {
        Tree t;
        ::unlink(t.sock.c_str());
        check(::symlink("/nonexistent/nowhere", t.sock.c_str()) == 0, "(a dangling link is in place)");
        check(refused_present(service::verify_engine_socket(t.sock, me)), "a dangling link is refused");
    }
    {
        Tree t;
        ::unlink(t.sock.c_str());
        const int fd = ::open(t.sock.c_str(), O_CREAT | O_WRONLY, 0666);
        ::close(fd);
        check(refused_present(service::verify_engine_socket(t.sock, me)), "a regular file is refused");
    }
    {
        // The folder above is writable by others: they could swap the whole
        // engine folder for another one.
        Tree t;
        ::chmod(t.base.c_str(), 0777);
        check(refused_present(service::verify_engine_socket(t.sock, me)),
              "a folder that others could replace is refused");
        ::chmod(t.base.c_str(), 0755);
    }
    {
        Tree t;
        check(!service::verify_engine_socket(t.sock, me + 1).ok,
              "a tree made by somebody other than the engine is refused");
    }
    check(!service::verify_engine_socket("engine/api.sock", me).ok, "a relative path is refused");
    check(!service::verify_engine_socket("", me).ok, "an empty path is refused");
    check(!service::verify_engine_socket("/api.sock", me).ok, "a socket with no folder of its own is refused");
    check(!service::verify_engine_socket("/tmp/" + std::string(200, 'a') + "/api.sock", me).ok,
          "a path too long to connect to is refused, not cut short");
}

// What the listener sees of one connection: -2 nothing connected, -1 a
// connection with nothing to read yet, 0 a connection closed without a byte,
// >0 bytes that were written to it.
long seen_by(int listener) {
    ::fcntl(listener, F_SETFL, ::fcntl(listener, F_GETFL, 0) | O_NONBLOCK);
    int conn = -1;
    for (int i = 0; i < 100 && conn < 0; ++i) {
        conn = ::accept(listener, nullptr, nullptr);
        if (conn < 0) {
            ::usleep(2000);
        }
    }
    if (conn < 0) {
        return -2;
    }
    ::usleep(20000);
    char buffer[64];
    const long n = ::recv(conn, buffer, sizeof(buffer), MSG_DONTWAIT);
    ::close(conn);
    return n;
}

void test_peer_check(uid_t me) {
    std::printf("\n  the check made after connecting\n");
    {
        Tree t;
        std::string why;
        const int fd = service::connect_to_peer(t.sock, me, why);
        check(fd >= 0, "a listener that is the engine's account is connected to");
        if (fd >= 0) {
            uid_t peer = static_cast<uid_t>(-1);
            check(service::peer_uid(fd, peer) && peer == me, "...and the system names that account as the peer");
            check((::fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0, "...on a descriptor that never blocks the keyboard");
            check((::fcntl(fd, F_GETFD, 0) & FD_CLOEXEC) != 0, "...and is not handed to child processes");
            check(seen_by(t.listener) == -1, "...with nothing written to it");
            ::close(fd);
        }
    }
    {
        Tree t;
        std::string why;
        const int fd = service::connect_to_peer(t.sock, me + 1, why);
        check(fd < 0 && why.find("another account") != std::string::npos,
              "a listener that is some other account is refused, and it says so");
        check(seen_by(t.listener) == 0, "...and that listener was sent nothing at all");
    }
    {
        // The engine was killed: its socket file is still there, nobody listens.
        Tree t;
        ::close(t.listener);
        t.listener = -1;
        std::string why;
        check(service::connect_to_peer(t.sock, me, why) < 0 && !why.empty(),
              "a socket nobody listens on fails at once, with a reason");
    }
    {
        std::string why;
        check(service::connect_to_peer("/tmp/" + std::string(200, 'a'), me, why) < 0,
              "a path too long to connect to is refused");
    }
}

void test_rule(uid_t me) {
    std::printf("\n  the rule: socket, or nothing, or the old port\n");
    const std::string legacy = "http://127.0.0.1:8000";
    {
        Tree t;
        const std::string marker = t.base + "/marker";
        const std::string none = t.base + "/no-marker";
        ::close(::open(marker.c_str(), O_CREAT | O_WRONLY, 0644));

        auto e = service::resolve_endpoint(t.sock, marker, me, legacy);
        check(e.link == EngineLink::Socket && e.socket_path == t.sock && e.base_url == "http://localhost",
              "a trusted socket is used");
        check(service::endpoint_label(e) == "engine socket" && service::endpoint_stamp(e) == "engine socket",
              "...and the Status page names it");
        e = service::resolve_endpoint(t.sock, none, me, legacy);
        check(e.link == EngineLink::Socket, "...even with no marker (an engine newer than its package)");

        // The engine goes down. THE case: port 8000 must not be the answer.
        ::close(t.listener);
        t.listener = -1;
        ::unlink(t.sock.c_str());
        e = service::resolve_endpoint(t.sock, marker, me, legacy);
        check(e.link == EngineLink::Refused, "engine down, socket expected: nothing is contacted");
        check(e.base_url.empty() && e.socket_path.empty(), "...there is no address to send anything to");
        check(e.why == "the engine is not running" && service::endpoint_label(e) == e.why,
              "...and the reason is the ordinary one");
        check(service::endpoint_stamp(e) == "no engine socket", "...in a few words beside the headline");

        // Something that is not the engine's turns up where the socket was.
        ::chmod(t.dir.c_str(), 0777);
        t.listener = listen_at(t.sock);
        e = service::resolve_endpoint(t.sock, marker, me, legacy);
        check(e.link == EngineLink::Refused && e.why != "the engine is not running" && !e.why.empty(),
              "a socket that fails the checks: refused, with its own reason");
        e = service::resolve_endpoint(t.sock, none, me, legacy);
        check(e.link == EngineLink::Legacy && e.base_url == legacy,
              "...but with no marker it cannot stop an old engine being reached");

        // The engine comes back.
        ::chmod(t.dir.c_str(), 0755);
        e = service::resolve_endpoint(t.sock, marker, me, legacy);
        check(e.link == EngineLink::Socket, "the engine is back: the socket is used again");
    }
    {
        Tree t;
        ::close(t.listener);
        t.listener = -1;
        ::unlink(t.sock.c_str());
        const std::string none = t.base + "/no-marker";
        auto e = service::resolve_endpoint(t.sock, none, me, legacy);
        check(e.link == EngineLink::Legacy && e.base_url == legacy,
              "no socket and no marker (an engine from before): the old port, as ever");
        check(service::endpoint_label(e) == "127.0.0.1:8000, not verified",
              "...and the Status page says it is not verified");
        check(service::endpoint_stamp(e) == "port 8000, not verified",
              "...in a form short enough to sit beside the headline");
        service::EngineEndpoint no_port = e;
        no_port.base_url = "http://engine.invalid";
        check(service::endpoint_stamp(no_port) == "not verified" &&
                  service::endpoint_stamp(e).size() <= 24 && service::endpoint_stamp(no_port).size() <= 24,
              "...whatever the address looks like");

        // Whatever is at the marker's path counts. It can only make the panel
        // stricter, so nothing is gained by planting one.
        const std::string odd = t.base + "/odd-marker";
        check(::symlink("/nonexistent", odd.c_str()) == 0, "(a dangling link stands where the marker goes)");
        e = service::resolve_endpoint(t.sock, odd, me, legacy);
        check(e.link == EngineLink::Refused, "a marker of any kind means: no port");
        e = service::resolve_endpoint(t.sock, t.dir, me, legacy);
        check(e.link == EngineLink::Refused, "...a folder there included");
    }
}

void test_dev_overrides(uid_t me) {
    std::printf("\n  the simulator's and the tests' overrides\n");
    Tree t;
    const std::string marker = t.base + "/marker";
    ::close(::open(marker.c_str(), O_CREAT | O_WRONLY, 0644));

    ::setenv("P4WNP1_API", "http://127.0.0.1:8099/", 1);
    auto e = service::engine_endpoint();
    check(e.link == EngineLink::Legacy && e.base_url == "http://127.0.0.1:8099",
          "P4WNP1_API with a URL: that URL, as the demo and tests always passed");

    ::setenv("P4WNP1_API", ("unix:" + t.sock).c_str(), 1);
    ::setenv("P4WNP1_ENGINE_MARKER", marker.c_str(), 1);
    ::setenv("P4WNP1_ENGINE_UID", std::to_string(me).c_str(), 1);
    e = service::engine_endpoint();
    check(e.link == EngineLink::Socket && e.socket_path == t.sock && e.engine_uid == me,
          "P4WNP1_API=unix:PATH with the engine's account named: that socket");

    // The attack, as the device sees it: the panel expects root, and the
    // thing answering on the socket is an ordinary account's.
    ::setenv("P4WNP1_ENGINE_UID", "0", 1);
    e = service::engine_endpoint();
    check(me == 0 || e.link == EngineLink::Refused,
          "expecting root, a socket an ordinary account made is refused");
    ::setenv("P4WNP1_ENGINE_UID", "not-a-number", 1);
    e = service::engine_endpoint();
    check(e.engine_uid == 0, "an account that is not a number is read as root, never as anyone");
    ::unsetenv("P4WNP1_API");
    ::unsetenv("P4WNP1_ENGINE_MARKER");
    ::unsetenv("P4WNP1_ENGINE_UID");
}

// Needs two accounts, so it runs only as root: everything here expects the
// engine to be root (0) and puts `nobody` somewhere it should not be.
void test_two_accounts() {
    std::printf("\n  with a second account (running as root)\n");
    {
        Tree t;
        check(service::verify_engine_socket(t.sock, 0).ok, "root's tree, expecting root: accepted");
        check(::chown(t.dir.c_str(), kOther, kOther) == 0, "(the folder is given to another account)");
        const auto r = service::verify_engine_socket(t.sock, 0);
        check(refused_present(r) && r.why == "the engine socket's folder is not the engine's",
              "a folder that is another account's is refused, by that rule");
    }
    {
        Tree t;
        check(::chown(t.sock.c_str(), kOther, kOther) == 0, "(the socket is given to another account)");
        const auto r = service::verify_engine_socket(t.sock, 0);
        check(refused_present(r) && r.why == "the engine socket is not the engine's",
              "a socket that is another account's is refused, by that rule");
    }
    {
        Tree t;
        check(::chown(t.base.c_str(), kOther, kOther) == 0, "(the folder above is given to another account)");
        const auto r = service::verify_engine_socket(t.sock, 0);
        check(refused_present(r) && r.why == "others can replace the engine socket's folder",
              "a folder above that is another account's is refused, by that rule");
    }
    {
        // The whole tree is another account's: what a squatter can actually build.
        Tree t;
        check(::chown(t.sock.c_str(), kOther, kOther) == 0 && ::chown(t.dir.c_str(), kOther, kOther) == 0 &&
                  ::chown(t.base.c_str(), kOther, kOther) == 0,
              "(a whole tree is given to another account)");
        check(!service::verify_engine_socket(t.sock, 0).ok, "a tree another account built is refused");
        const std::string marker = "/tmp";  // anything that exists
        const auto e = service::resolve_endpoint(t.sock, marker, 0, "http://127.0.0.1:8000");
        check(e.link == EngineLink::Refused, "...and with the marker there, nothing is contacted");
    }
    {
        // Everything on disk is root's; the process listening is not. Another
        // account binds the socket in its own folder, root moves it into
        // place and takes the file. Only the peer check can see this.
        Tree t;
        ::close(t.listener);
        t.listener = -1;
        ::unlink(t.sock.c_str());
        const std::string theirs = t.base + "/theirs";
        mkdir_p(theirs, 0755);
        check(::chown(theirs.c_str(), kOther, kOther) == 0, "(another account has a folder of its own)");
        int ready[2];
        if (::pipe(ready) != 0) {
            std::exit(2);
        }
        const pid_t child = ::fork();
        if (child == 0) {
            if (::setgid(kOther) != 0 || ::setuid(kOther) != 0) {
                ::_exit(3);
            }
            const int fd = listen_at(theirs + "/api.sock");
            (void)!::write(ready[1], "r", 1);
            const long seen = seen_by(fd);  // waits ~0.2 s for a connection
            ::_exit(seen == 0 ? 0 : (seen == -2 ? 4 : 5));
        }
        char byte = 0;
        (void)!::read(ready[0], &byte, 1);
        check(::rename((theirs + "/api.sock").c_str(), t.sock.c_str()) == 0 && ::chown(t.sock.c_str(), 0, 0) == 0,
              "(their listening socket is moved into root's folder and made root's)");
        check(service::verify_engine_socket(t.sock, 0).ok, "on disk it now passes every check");
        std::string why;
        const int fd = service::connect_to_peer(t.sock, 0, why);
        check(fd < 0 && why.find("another account") != std::string::npos,
              "but the system says who is listening, and it is refused");
        if (fd >= 0) {
            ::close(fd);
        }
        int status = 0;
        ::waitpid(child, &status, 0);
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "...and that listener was sent nothing at all");
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "device") {
        // Built with P4WNP1_DEV_OVERRIDES=0, as the device is. Whoever can set
        // the panel's environment must not be able to say where the engine is.
        std::printf("Engine endpoint, device build\n\n");
        ::setenv("P4WNP1_API", "http://elsewhere.invalid:8000", 1);
        ::setenv("P4WNP1_ENGINE_UID", "65534", 1);
        ::setenv("P4WNP1_ENGINE_MARKER", "/nonexistent", 1);
        const auto e = service::engine_endpoint();
        check(e.engine_uid == 0, "the engine is root, whatever the environment says");
        check(e.base_url != "http://elsewhere.invalid:8000", "P4WNP1_API moves nothing");
        check(e.link != EngineLink::Socket || e.socket_path == service::kEngineSocket,
              "the socket is the fixed one or none");
        check(e.link != EngineLink::Legacy || e.base_url == service::kLegacyEngineUrl,
              "the port is the fixed one or none");
        std::printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    std::printf("Engine socket trust\n");
    const uid_t me = ::geteuid();
    test_path_checks(me);
    test_peer_check(me);
    test_rule(me);
    test_dev_overrides(me);
    if (me == 0) {
        test_two_accounts();
    }
    else {
        std::printf("\n  with a second account: SKIPPED (not root; the container run covers it)\n");
    }
    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
