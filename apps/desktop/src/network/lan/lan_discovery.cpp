#include "lan_discovery.h"

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>
#include <asio/steady_timer.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <set>
#include <string_view>

#include "lan_identity.h"

namespace crossdesk::lan {
namespace {

using Udp = asio::ip::udp;

std::string NormalizeDigits9(std::string_view raw) {
  std::string out;
  out.reserve(9);
  for (char c : raw) {
    if (c >= '0' && c <= '9') out.push_back(c);
  }
  return out;
}

std::set<std::string> CollectBroadcastTargets() {
  std::set<std::string> targets;
  targets.insert("255.255.255.255");
  for (const auto& iface : LocalIpInterfaces(false)) {
    if (iface.address.find(':') != std::string::npos) continue;
    const auto dot = iface.address.rfind('.');
    if (dot != std::string::npos) {
      targets.insert(iface.address.substr(0, dot + 1) + "255");
    }
  }
  return targets;
}

}  // namespace

struct LanDiscoveryResponder::Impl {
  asio::io_context io;
  std::unique_ptr<Udp::socket> socket;
  std::function<LocalPeerAdvertisement()> provider;
  std::thread worker;
  std::atomic<bool> stopping{false};
  std::array<char, 512> buf{};
  Udp::endpoint sender;

  void ArmReceive() {
    if (stopping.load() || !socket || !socket->is_open()) return;
    socket->async_receive_from(
        asio::buffer(buf), sender,
        [this](const asio::error_code& ec, std::size_t n) {
          if (ec || stopping.load()) return;
          std::string_view msg(buf.data(), n);
          constexpr std::string_view kPrefix = "TOROBYTE_WHOIS:";
          if (msg.size() > kPrefix.size() && msg.substr(0, kPrefix.size()) == kPrefix) {
            const std::string want = NormalizeDigits9(msg.substr(kPrefix.size()));
            if (want.size() == 9 && provider) {
              const auto adv = provider();
              if (adv.accepting && adv.lan_port > 0 && NormalizeDigits9(adv.id9) == want) {
                nlohmann::json j{
                    {"id", want},
                    {"port", adv.lan_port},
                    {"synced", adv.password_synced ? 1 : 0},
                };
                const std::string reply = "TOROBYTE_HERE:" + j.dump();
                asio::error_code send_ec;
                socket->send_to(asio::buffer(reply), sender, 0, send_ec);
              }
            }
          }
          ArmReceive();
        });
  }
};

LanDiscoveryResponder::LanDiscoveryResponder() = default;
LanDiscoveryResponder::~LanDiscoveryResponder() { Stop(); }

void LanDiscoveryResponder::Start(std::function<LocalPeerAdvertisement()> provider) {
  if (impl_) return;
  auto impl = std::make_unique<Impl>();
  impl->provider = std::move(provider);
  asio::error_code ec;
  impl->socket = std::make_unique<Udp::socket>(impl->io);
  impl->socket->open(Udp::v4(), ec);
  if (ec) return;
  impl->socket->set_option(asio::socket_base::reuse_address(true), ec);
#if defined(SO_REUSEPORT) && !defined(_WIN32)
  int one = 1;
  ::setsockopt(impl->socket->native_handle(), SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
  impl->socket->set_option(asio::socket_base::broadcast(true), ec);
  impl->socket->bind(Udp::endpoint(Udp::v4(), kLanDiscoveryUdpPort), ec);
  if (ec) {
    impl->socket->close(ec);
    return;
  }
  impl->ArmReceive();
  impl->worker = std::thread([raw = impl.get()]() {
    asio::error_code run_ec;
    raw->io.run(run_ec);
  });
  impl_ = std::move(impl);
}

void LanDiscoveryResponder::Stop() {
  if (!impl_) return;
  impl_->stopping.store(true);
  asio::error_code ec;
  if (impl_->socket && impl_->socket->is_open()) {
    impl_->socket->close(ec);
  }
  impl_->io.stop();
  if (impl_->worker.joinable()) impl_->worker.join();
  impl_.reset();
}

std::optional<DiscoveredLanPeer> DiscoverLanPeerById(const std::string& id9,
                                                     int timeout_ms) {
  const std::string want = NormalizeDigits9(id9);
  if (want.size() != 9) return std::nullopt;

  asio::io_context io;
  asio::error_code ec;
  Udp::socket sock(io);
  sock.open(Udp::v4(), ec);
  if (ec) return std::nullopt;
  sock.set_option(asio::socket_base::broadcast(true), ec);
  sock.bind(Udp::endpoint(Udp::v4(), 0), ec);
  if (ec) return std::nullopt;

  const std::string probe = "TOROBYTE_WHOIS:" + want;
  for (const auto& bcast : CollectBroadcastTargets()) {
    asio::error_code addr_ec;
    const auto addr = asio::ip::make_address_v4(bcast, addr_ec);
    if (addr_ec) continue;
    asio::error_code send_ec;
    sock.send_to(asio::buffer(probe), Udp::endpoint(addr, kLanDiscoveryUdpPort), 0, send_ec);
  }

  std::optional<DiscoveredLanPeer> found;
  std::array<char, 512> buf{};
  Udp::endpoint sender;
  asio::steady_timer timer(io);
  timer.expires_after(std::chrono::milliseconds(timeout_ms));
  timer.async_wait([&](const asio::error_code&) {
    asio::error_code close_ec;
    sock.close(close_ec);
  });

  std::function<void()> do_recv;
  do_recv = [&]() {
    sock.async_receive_from(
        asio::buffer(buf), sender,
        [&](const asio::error_code& recv_ec, std::size_t n) {
          if (recv_ec) return;
          std::string_view msg(buf.data(), n);
          constexpr std::string_view kHere = "TOROBYTE_HERE:";
          if (msg.size() > kHere.size() && msg.substr(0, kHere.size()) == kHere) {
            auto j = nlohmann::json::parse(msg.substr(kHere.size()), nullptr, false);
            if (j.is_object() && NormalizeDigits9(j.value("id", "")) == want) {
              const unsigned port = j.value("port", 0u);
              const std::string ip = sender.address().to_string();
              if (port > 0 && port <= 65535 && !ip.empty() && ip.rfind("127.", 0) != 0) {
                found = DiscoveredLanPeer{
                    want,
                    ip,
                    port,
                    j.value("synced", 0) != 0,
                };
                timer.cancel();
                asio::error_code close_ec;
                sock.close(close_ec);
                return;
              }
            }
          }
          do_recv();
        });
  };
  do_recv();
  io.run(ec);
  return found;
}

}  // namespace crossdesk::lan
