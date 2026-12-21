#include "tcp_proxy.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace opengate::testing {
namespace {

struct Pair {
  int client;
  int broker;
};

int connect_to(std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  if (fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

// Copies what is readable on `from` to `to`. False when either side is done.
bool relay(int from, int to, bool swallow) {
  char buffer[4096];
  const ssize_t got = ::recv(from, buffer, sizeof buffer, 0);
  if (got <= 0) {
    return false;
  }
  if (swallow) {
    return true;
  }
  ssize_t sent = 0;
  while (sent < got) {
#ifdef MSG_NOSIGNAL
    const ssize_t n = ::send(to, buffer + sent, static_cast<std::size_t>(got - sent), MSG_NOSIGNAL);
#else
    const ssize_t n = ::send(to, buffer + sent, static_cast<std::size_t>(got - sent), 0);
#endif
    if (n <= 0) {
      return false;
    }
    sent += n;
  }
  return true;
}

}  // namespace

TcpProxy::TcpProxy(std::uint16_t target_port) : target_port_(target_port) {
  listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  int yes = 1;
  ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  socklen_t length = sizeof address;
  if (listen_fd_ < 0 ||
      ::bind(listen_fd_, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
      ::listen(listen_fd_, 16) != 0 ||
      ::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
    std::cerr << "TcpProxy: cannot listen on loopback\n";
    std::abort();
  }
  port_ = ntohs(address.sin_port);
  thread_ = std::thread([this] { run(); });
}

TcpProxy::~TcpProxy() {
  stop_.store(true);
  thread_.join();
  ::close(listen_fd_);
}

void TcpProxy::drop_connections() {
  const int request = drop_requests_.fetch_add(1) + 1;
  while (drops_done_.load() < request) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void TcpProxy::run() {
  std::vector<Pair> pairs;
  const auto close_pair = [](const Pair& pair) {
    ::close(pair.client);
    ::close(pair.broker);
  };
  while (!stop_.load()) {
    const int requested = drop_requests_.load();
    if (drops_done_.load() < requested) {
      for (const Pair& pair : pairs) {
        close_pair(pair);
      }
      pairs.clear();
      drops_done_.store(requested);
    }

    std::vector<pollfd> fds;
    fds.push_back(pollfd{listen_fd_, POLLIN, 0});
    for (const Pair& pair : pairs) {
      fds.push_back(pollfd{pair.client, POLLIN, 0});
      fds.push_back(pollfd{pair.broker, POLLIN, 0});
    }
    if (::poll(fds.data(), static_cast<nfds_t>(fds.size()), 5) <= 0) {
      continue;
    }

    std::vector<Pair> alive;
    for (std::size_t i = 0; i < pairs.size(); ++i) {
      const short client_events = fds[1 + 2 * i].revents;
      const short broker_events = fds[2 + 2 * i].revents;
      bool ok = true;
      if (client_events != 0) {
        ok = ok && relay(pairs[i].client, pairs[i].broker, swallow_.load());
      }
      if (ok && broker_events != 0) {
        ok = ok && relay(pairs[i].broker, pairs[i].client, false);
      }
      if (ok) {
        alive.push_back(pairs[i]);
      } else {
        close_pair(pairs[i]);
      }
    }
    pairs.swap(alive);

    if ((fds[0].revents & POLLIN) != 0) {
      const int client = ::accept(listen_fd_, nullptr, nullptr);
      if (client >= 0) {
        accepted_.fetch_add(1);
        const int broker = refuse_.load() ? -1 : connect_to(target_port_);
        if (broker < 0) {
          ::close(client);
        } else {
#ifdef SO_NOSIGPIPE
          int yes = 1;
          ::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
          ::setsockopt(broker, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
          pairs.push_back(Pair{client, broker});
        }
      }
    }
  }
  for (const Pair& pair : pairs) {
    close_pair(pair);
  }
}

}  // namespace opengate::testing
