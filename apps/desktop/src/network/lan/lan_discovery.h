#ifndef CROSSDESK_NETWORK_LAN_DISCOVERY_H_
#define CROSSDESK_NETWORK_LAN_DISCOVERY_H_

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace crossdesk::lan {

constexpr unsigned kLanDiscoveryUdpPort = 52887;

struct LocalPeerAdvertisement {
  std::string id9;
  unsigned lan_port = 52888;
  bool password_synced = false;
  bool accepting = false;
};

struct DiscoveredLanPeer {
  std::string id9;
  std::string ip;
  unsigned port = 52888;
  bool password_synced = false;
};

// Lightweight background UDP responder that replies to TOROBYTE_WHOIS:<id9>
// broadcasts on the local network so same-LAN technicians discover the exact
// reachable IP + port even without Internet connectivity.
class LanDiscoveryResponder {
 public:
  LanDiscoveryResponder();
  ~LanDiscoveryResponder();

  LanDiscoveryResponder(const LanDiscoveryResponder&) = delete;
  LanDiscoveryResponder& operator=(const LanDiscoveryResponder&) = delete;

  void Start(std::function<LocalPeerAdvertisement()> provider);
  void Stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Broadcasts TOROBYTE_WHOIS:<id9> across local IPv4 subnets and waits up to
// timeout_ms for a matching peer on the same LAN.
std::optional<DiscoveredLanPeer> DiscoverLanPeerById(const std::string& id9,
                                                     int timeout_ms = 180);

}  // namespace crossdesk::lan

#endif  // CROSSDESK_NETWORK_LAN_DISCOVERY_H_
