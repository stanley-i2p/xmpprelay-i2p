#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <regex>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <chrono> 
#include <iomanip> 


const size_t BUFFER_SIZE = 65536; // 64KB for performance???

// Relay data between two sockets 
void bridge(int src, int dst) {
    std::vector<char> buffer(BUFFER_SIZE);
    ssize_t bytes;
    while ((bytes = recv(src, buffer.data(), buffer.size(), 0)) > 0) {
        if (send(dst, buffer.data(), bytes, 0) < 0) break;
    }
    // Shut down writing to signal EOF to the other side
    shutdown(dst, SHUT_WR);
}

// Manual SOCKS5 handshake 
bool socks5_connect(int sock, const std::string& host, int port) {
    // 1. Greeting: No Auth
    unsigned char greet[] = {0x05, 0x01, 0x00};
    send(sock, greet, 3, 0);
    unsigned char resp[2];
    if (recv(sock, resp, 2, 0) < 2 || resp[1] != 0x00) return false;

    // Connection Request (CMD CONNECT, ATYP Domain Name)
    std::vector<unsigned char> req = {0x05, 0x01, 0x00, 0x03}; 
    req.push_back(static_cast<unsigned char>(host.length()));
    req.insert(req.end(), host.begin(), host.end());
    req.push_back((port >> 8) & 0xFF);
    req.push_back(port & 0xFF);

    send(sock, req.data(), req.size(), 0);
    unsigned char conn_resp[10]; // Typically 10 bytes for IPv4 success
    return recv(sock, conn_resp, 10, 0) > 0 && conn_resp[1] == 0x00;
}


void handle_client(int client_fd, std::string proxy_host, int proxy_port) {
    std::vector<char> initial_buff(BUFFER_SIZE);
    ssize_t n = recv(client_fd, initial_buff.data(), initial_buff.size(), 0);
    if (n <= 0) { close(client_fd); return; }

    std::string request(initial_buff.data(), n);
    
    std::regex xmpp_reg("to='([^']+)'");
    std::smatch match;
    std::string domain;

    if (std::regex_search(request, match, xmpp_reg)) {
        std::string full_match = match.str(1);
        std::regex domain_reg("[a-zA-Z0-9-]+\\.[a-zA-Z0-9-]+\\.i2p");
        std::smatch domain_match;
        if (std::regex_search(full_match, domain_match, domain_reg)) {
            domain = domain_match.str();
        }
    }

    if (domain.empty()) {
        close(client_fd);
        return;
    }

    // --- LOCAL TIME LOGGING HERE
    auto now = std::chrono::system_clock::now();
    auto in_time_t = std::chrono::system_clock::to_time_t(now);
    std::tm bt = *std::localtime(&in_time_t);

    std::cout << "[" << std::put_time(&bt, "%Y-%m-%d %H:%M:%S") << "] "
              << "Proxifying domain: " << domain << std::endl;
    // ---------------------------

    int proxy_fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in paddr{};
    paddr.sin_family = AF_INET;
    paddr.sin_port = htons(proxy_port);
    inet_pton(AF_INET, proxy_host.c_str(), &paddr.sin_addr);

    if (connect(proxy_fd, (struct sockaddr*)&paddr, sizeof(paddr)) == 0) {
        if (socks5_connect(proxy_fd, domain, 5269)) {
            send(proxy_fd, initial_buff.data(), n, 0);

            std::thread t1(bridge, client_fd, proxy_fd);
            std::thread t2(bridge, proxy_fd, client_fd);
            t1.join();
            t2.join();
        }
    }

    close(proxy_fd);
    close(client_fd);
}



int main(int argc, char* argv[]) {
    int local_port = 9626;
    std::string proxy_host = "127.0.0.1";
    int proxy_port = 4447;

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(local_port);

    bind(server_fd, (struct sockaddr*)&addr, sizeof(addr));
    listen(server_fd, 128);

    std::cout << "Listening on " << local_port << ", Proxying via " << proxy_host << ":" << proxy_port << std::endl;

    while (true) {
        int client = accept(server_fd, nullptr, nullptr);
        if (client >= 0) {
            std::thread(handle_client, client, proxy_host, proxy_port).detach();
        }
    }
    return 0;
}
