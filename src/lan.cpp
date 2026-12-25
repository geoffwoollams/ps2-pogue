// The class PCSX2 has for a real network card (PCAPAdapter) is this here: its own needs root's rights, and sees the whole network.
//
// Each frame goes in one UDP packet, to the console it is for, or to each one there is if it is for all: no broadcasts, which Wi-Fi delays and
// loses. The consoles find each other by a greeting, sent to every address peers.c gives. No port is open until the game sends its
// first frame, which a console on a network always does first, to ask for an address.
#include "lan.h"
#include "peers.h"
#include "settings.h"

#include "PrecompiledHeader.h"
#include "DEV9/DEV9.h"
#include "DEV9/pcap_io.h"
#include "GS.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <mutex>

namespace pogue::lan {

namespace {

using Mac = std::array<uint8_t, 6>;
using Bytes = std::vector<uint8_t>;

// What is sent: MARK, VERSION, one of Kind, then the frame, or for the others a Greeting: the console's MAC and IP address (or 0.0.0.0), and
// a number of the program's own
constexpr char MARK[] = "ps2lan";
constexpr uint8_t VERSION = 1;
enum Kind : uint8_t { FRAME, HELLO, ANSWER, BYE };
constexpr size_t HEAD = 8, GREETING = HEAD + 6 + 4 + 4, LEAST = 14, MOST = 1514;

constexpr uint16_t PORT = 27520; // and those after it, for several on one computer
constexpr int PORTS = 8;
constexpr size_t STATIONS = 32, COMPUTERS = 2 * STATIONS;
constexpr int MENTIONS = 200;
constexpr uint64_t GREET_EVERY = 2000, GONE_AFTER = 15'000, MOVED_AFTER = 5000; // milliseconds
constexpr uint64_t OFFER_AFTER = 300; // for the others to say which addresses they have
constexpr uint64_t TALKING = 5000;
constexpr int ASK_TIMES = 6;
constexpr uint64_t ASK_EVERY = 5000;

// The consoles' own network, 172.30.0.0/16, is the same whether a game goes by the mask or by the old classes. .0.1 only gives out addresses
constexpr uint32_t NETWORK = 0xAC1E0000, MASK = 0xFFFF0000, SERVER = NETWORK | 1;
constexpr Mac SERVER_MAC = {0x02, 0x50, 0x53, 0x32, 0x00, 0x01}, EVERYONE = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct Station
{
  Mac mac;
  sockaddr_in at;
  int index; // of the interface it is on
  uint32_t ip;
  uint64_t seen, reached; // heard at all, and by this way
};

// Another computer with a console on it, see Ask
struct Computer
{
  in_addr at;
  int index;
  int times; // still to be asked
  uint64_t due;
};

struct Reply
{
  uint64_t due;
  Bytes frame;
  bool offer; // of an address, which may have to be another by then
};

// How far the race of one of the other consoles may be, see Turn
struct Race
{
  uint32_t ip;
  uint16_t first, newest; // steps
  uint64_t begun, seen; // the first one's turn
};

Mac s_mac;
// The one the game uses, which is another after loading a state that a copy with another address saved. It is changed on the way
Mac s_game_mac;
uint32_t s_instance;
fs::path s_file;
std::atomic<uint64_t> s_sent, s_heard;
std::atomic<bool> s_used; // by the game

std::mutex s_lock; // for all of these
int s_socket = -1, s_wake = -1;
bool s_tried, s_twin, s_other_version, s_closing;
int s_mentioned; // lines about consoles that came or went
uint16_t s_port;
uint32_t s_ip; // the game's, or the one it is going to get
uint64_t s_greeted, s_opened;
unsigned s_guess;
std::vector<Station> s_stations;
std::vector<Computer> s_computers;
std::vector<Reply> s_replies;
std::vector<Race> s_races;

uint64_t Now()
{
  return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

uint64_t Hash(const void* data, size_t size, uint64_t hash = 0xCBF29CE484222325)
{
  for (size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001B3;
  hash = (hash ^ hash >> 30) * 0xBF58476D1CE4E5B9;
  return hash ^ hash >> 31;
}

uint32_t Get(const uint8_t* at, int bytes)
{
  uint32_t value = 0;
  for (int i = 0; i < bytes; ++i) value = value << 8 | at[i];
  return value;
}

void Put(uint8_t* at, uint32_t value, int bytes)
{
  for (int i = bytes; i-- > 0; value >>= 8) at[i] = uint8_t(value);
}

std::string Name(const Mac& mac)
{
  char text[18];
  std::snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return text;
}

std::string Name(uint32_t ip)
{
  char text[16];
  std::snprintf(text, sizeof text, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
  return text;
}

void Wake()
{
  const uint64_t one = 1;
  if (s_wake >= 0) [[maybe_unused]] const ssize_t wrote = write(s_wake, &one, sizeof one);
}

// ---- sending

// By that interface, or for 0 by the one the routes say
void SendTo(const sockaddr_in& at, int index, const void* data, size_t size)
{
  iovec part = {const_cast<void*>(data), size};
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(in_pktinfo))] = {};
  msghdr message{};
  message.msg_name = const_cast<sockaddr_in*>(&at), message.msg_namelen = sizeof at;
  message.msg_iov = &part, message.msg_iovlen = 1;
  message.msg_control = control, message.msg_controllen = sizeof control;
  cmsghdr* const head = CMSG_FIRSTHDR(&message);
  head->cmsg_level = IPPROTO_IP, head->cmsg_type = IP_PKTINFO, head->cmsg_len = CMSG_LEN(sizeof(in_pktinfo));
  in_pktinfo info{};
  info.ipi_ifindex = index;
  std::memcpy(CMSG_DATA(head), &info, sizeof info);
  sendmsg(s_socket, &message, MSG_DONTWAIT | MSG_NOSIGNAL);
}

std::array<uint8_t, GREETING> Greeting(Kind kind)
{
  std::array<uint8_t, GREETING> data;
  std::memcpy(&data[0], MARK, 6);
  data[6] = VERSION, data[7] = kind;
  std::memcpy(&data[HEAD], s_mac.data(), 6);
  Put(&data[HEAD + 6], s_ip, 4), Put(&data[HEAD + 10], s_instance, 4);
  return data;
}

// To the other copies on this computer, and to each console it knows
void Greet()
{
  s_greeted = Now();
  const auto hello = Greeting(HELLO);
  for (int i = 0; i < PORTS; ++i)
  {
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_port = htons(uint16_t(PORT + i)), to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    SendTo(to, 0, hello.data(), hello.size());
  }
  for (const Station& each : s_stations)
    if (s_greeted - each.seen < GONE_AFTER) SendTo(each.at, each.index, hello.data(), hello.size());
}

// Greets every port of a computer that has a console: there can be more of them on it. In a large network without broadcasts peers.c greets
// only the first port at first, and seldom once anybody is known
void Ask()
{
  const uint64_t now = Now();
  const auto hello = Greeting(HELLO);
  for (Computer& each : s_computers)
  {
    if (each.due > now) continue;
    for (int i = 0; i < PORTS; ++i)
    {
      sockaddr_in to{};
      to.sin_family = AF_INET, to.sin_port = htons(uint16_t(PORT + i)), to.sin_addr = each.at;
      SendTo(to, each.index, hello.data(), hello.size());
    }
    --each.times, each.due = now + ASK_EVERY;
  }
  std::erase_if(s_computers, [](const Computer& each) { return !each.times; });
}

// To where others may be
void Search()
{
  const uint64_t now = Now();
  const bool found = std::any_of(s_stations.begin(), s_stations.end(), [&](const Station& each) { return now - each.seen < GONE_AFTER; });
  auto hello = Greeting(HELLO);
  peers_greet(found, [](void* data, const sockaddr_in* to) { SendTo(*to, 0, data, GREETING); }, hello.data());
}

bool Open()
{
  if (s_tried) return s_socket >= 0;
  s_tried = true;
  const int file = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  const auto set = [&](int level, int name, int value) { setsockopt(file, level, name, &value, sizeof value); };
  set(SOL_SOCKET, SO_BROADCAST, 1);
  set(SOL_SOCKET, SO_RCVBUF, 1 << 18);
  set(IPPROTO_IP, IP_PKTINFO, 1);
  set(IPPROTO_IP, IP_TOS, 0xB8);  // Wi-Fi sends it before downloads
  set(IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DONT);
  int error = file < 0 ? errno : EADDRINUSE;
  for (int i = 0; i < PORTS && file >= 0 && error == EADDRINUSE; ++i)
  {
    sockaddr_in at{};
    at.sin_family = AF_INET, at.sin_port = htons(uint16_t(PORT + i));
    error = bind(file, reinterpret_cast<const sockaddr*>(&at), sizeof at) ? errno : 0;
    if (!error) s_port = uint16_t(PORT + i);
  }
  if (error)
  {
    Log("error lan: no port can be opened: %s", std::strerror(error));
    if (file >= 0) close(file);
    return false;
  }
  s_socket = file;
  s_used = true;
  s_opened = Now();
  Log("lan: the game uses the network: UDP port %u, this console is %s", s_port, Name(s_mac).c_str());
  const std::string list = pogue::Get("lan_peers");
  const PeersSetup setup = {list.c_str(), PORT, PORTS, [](const char* line) { Log("lan: %s", line); }};
  if (!peers_start(&setup)) Log("warning lan: only consoles on this computer can be found");
  Greet();
  Wake();
  return true;
}

// ---- the other consoles

bool Alive(const Station& station) { return Now() - station.seen < GONE_AFTER; }

Station* Find(const Mac& mac)
{
  for (Station& each : s_stations)
    if (each.mac == mac && Alive(each)) return &each;
  return nullptr;
}

// How good a way to a console is: this computer's own, a local network, or anything else
int Rank(const sockaddr_in& at)
{
  const uint32_t ip = at.sin_addr.s_addr;
  return ntohl(ip) >> 24 == 127 ? 3 : peers_here(ip) ? 2 : peers_in_broadcast(ip) ? 1 : 0;
}

// Anyone can say so many of them come and go that the log would fill the disk
bool Mention()
{
  if (s_mentioned == MENTIONS) Log("lan: no more consoles that come or go are told of here");
  return s_mentioned <= MENTIONS && ++s_mentioned <= MENTIONS;
}

// One that can be reached in several ways stays at the first, but for a better one, or if nothing came that way for a while
Station* Learn(const Mac& mac, const sockaddr_in& at, int index)
{
  if (std::memcmp(mac.data(), s_mac.data(), 3)) return nullptr;
  Station* station = Find(mac);
  if (station)
  {
    station->seen = Now();
    const bool same = station->at.sin_addr.s_addr == at.sin_addr.s_addr && station->at.sin_port == at.sin_port;
    if (!same && Rank(at) <= Rank(station->at) && Now() - station->reached < MOVED_AFTER) return station;
    station->reached = Now();
    if (same) return station;
  }
  else
  {
    s_stations.erase(std::remove_if(s_stations.begin(), s_stations.end(), [](const Station& each) { return !Alive(each); }), s_stations.end());
    if (s_stations.size() >= STATIONS) return nullptr;
    s_stations.push_back({mac, {}, 0, 0, Now(), Now()});
    station = &s_stations.back();
  }
  station->at = at, station->index = index;
  if (!peers_here(at.sin_addr.s_addr))
  {
    std::erase_if(s_computers, [&](const Computer& each) { return each.at.s_addr == at.sin_addr.s_addr; });
    if (s_computers.size() < COMPUTERS) s_computers.push_back({at.sin_addr, index, ASK_TIMES, Now()});
  }
  if (Mention()) Log("lan: console %s at %s:%u", Name(mac).c_str(), Name(ntohl(at.sin_addr.s_addr)).c_str(), ntohs(at.sin_port));
  return station;
}

// A copy of this one's data folder, on a copy of this computer. Neither hears the other; the next start has another address
void Twin()
{
  if (s_twin) return;
  s_twin = true;
  Log("warning lan: another console has this one's address, so they can't see each other until this one was started again");
  std::error_code error;
  fs::remove(s_file, error);
}

// ---- addresses, by DHCP (RFC 2131)

bool Taken(uint32_t ip)
{
  return std::any_of(s_stations.begin(), s_stations.end(), [&](const Station& each) { return each.ip == ip && Alive(each); });
}

// The first guess is always the same
uint32_t Guess()
{
  const uint64_t hash = Hash(s_mac.data(), s_mac.size(), s_guess++);
  return NETWORK | uint32_t(1 + hash % 254) << 8 | uint32_t(1 + (hash >> 32) % 254);
}

uint16_t Sum(const uint8_t* data, size_t size, uint32_t sum = 0)
{
  for (size_t i = 0; i < size; ++i) sum += i & 1 ? data[i] : uint32_t(data[i]) << 8;
  while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
  return uint16_t(~sum);
}

void Answer(uint64_t due, Bytes frame, bool offer = false)
{
  if (s_replies.size() < 16) s_replies.push_back({due, std::move(frame), offer});
  Wake();
}

constexpr size_t IP = 14, UDP = IP + 20, DHCP = UDP + 8, OPTIONS = DHCP + 240;

// `asked` is a whole frame with a DHCP message in it
Bytes DhcpReply(const uint8_t* asked, uint8_t type)
{
  Bytes frame(OPTIONS + 60);
  uint8_t* const f = frame.data();
  std::memcpy(f, s_mac.data(), 6), std::memcpy(f + 6, SERVER_MAC.data(), 6), Put(f + 12, 0x0800, 2);
  const size_t size = frame.size() - IP;
  f[IP] = 0x45, Put(f + IP + 2, uint32_t(size), 2), f[IP + 8] = 64, f[IP + 9] = 17;
  Put(f + IP + 12, SERVER, 4), Put(f + IP + 16, INADDR_BROADCAST, 4);
  Put(f + IP + 10, Sum(f + IP, 20), 2);
  Put(f + UDP, 67, 2), Put(f + UDP + 2, 68, 2), Put(f + UDP + 4, uint32_t(size - 20), 2);
  std::memcpy(f + DHCP, asked + DHCP, 44); // who asked, and its number for this
  f[DHCP] = 2, f[DHCP + 3] = 0, Put(f + DHCP + 8, 0, 2);
  Put(f + DHCP + 16, type == 6 ? 0 : s_ip, 4), Put(f + DHCP + 20, SERVER, 4), Put(f + DHCP + 24, 0, 4);
  Put(f + DHCP + 236, 0x63825363, 4);
  uint8_t* o = f + OPTIONS;
  const auto option = [&](uint8_t code, uint32_t value, uint8_t bytes) { *o++ = code, *o++ = bytes, Put(o, value, bytes), o += bytes; };
  option(53, type, 1), option(54, SERVER, 4);
  // No router and no DNS: there is nothing else
  if (type != 6) option(51, 7 * 24 * 3600, 4), option(1, MASK, 4), option(28, NETWORK | 0xFFFF, 4);
  *o = 255;
  uint32_t sum = 17 + uint32_t(size - 20);
  for (const size_t i : {12, 14, 16, 18}) sum += Get(f + IP + i, 2);
  Put(f + UDP + 6, Sum(f + UDP, size - 20, sum), 2);
  return frame;
}

void Dhcp(const uint8_t* frame, size_t size)
{
  if (size < OPTIONS || frame[DHCP] != 1 || std::memcmp(frame + DHCP + 28, s_game_mac.data(), 6) || Get(frame + DHCP + 236, 4) != 0x63825363) return;
  uint8_t type = 0;
  uint32_t wanted = Get(frame + DHCP + 12, 4), server = SERVER; // the address it has already
  for (size_t at = OPTIONS; at + 1 < size && frame[at] != 255;)
  {
    if (!frame[at]) { ++at; continue; }
    const size_t length = frame[at + 1];
    if (at + 2 + length > size) return;
    if (frame[at] == 53 && length == 1) type = frame[at + 2];
    if (frame[at] == 50 && length == 4) wanted = Get(frame + at + 2, 4);
    if (frame[at] == 54 && length == 4) server = Get(frame + at + 2, 4);
    at += 2 + length;
  }
  if (type == 1) // discover
  {
    if ((s_ip & MASK) != NETWORK) s_ip = Guess();
    Greet();
    Answer(std::max(Now(), s_opened + OFFER_AFTER), DhcpReply(frame, 2), true);
  }
  else if (type == 3 && server == SERVER) // request
  {
    if ((s_ip & MASK) != NETWORK) s_ip = Guess();
    const bool right = wanted == s_ip;
    Log("lan: the game's address is %s%s", Name(wanted).c_str(), right ? "" : ", which isn't its own: it has to ask for another");
    Answer(Now(), DhcpReply(frame, right ? 5 : 6));
  }
  else if (type == 4) s_ip = Guess(); // someone has it
}

// ---- frames

bool IsIp(const uint8_t* frame, size_t size) { return size >= IP + 20 && Get(frame + 12, 2) == 0x0800; }

// A state saved by another copy has that copy's address in it, and that copy may be on this network: between
// the console and the network the two addresses change places
void Swap(uint8_t* frame, size_t size)
{
  if (s_game_mac == s_mac) return;
  const auto swap = [](uint8_t* mac) {
    if (!std::memcmp(mac, s_mac.data(), 6)) std::memcpy(mac, s_game_mac.data(), 6);
    else if (!std::memcmp(mac, s_game_mac.data(), 6)) std::memcpy(mac, s_mac.data(), 6);
  };
  swap(frame), swap(frame + 6);
  if (size >= 42 && Get(frame + 12, 2) == 0x0806) swap(frame + 22), swap(frame + 32);
}

void Send(uint8_t* frame, size_t size)
{
  if (size < LEAST || size > MOST) return;
  const uint32_t type = Get(frame + 12, 2);
  std::lock_guard lock(s_lock);
  if (std::memcmp(frame + 6, s_game_mac.data(), 6))
  {
    // The console's driver tries out the adapter with a frame that isn't one
    if (std::memcmp(frame + 6, s_mac.data(), 3) || (type != 0x0800 && type != 0x0806)) return;
    std::memcpy(s_game_mac.data(), frame + 6, 6);
  }
  Swap(frame, size);
  if (!Open()) return;
  const size_t header = IsIp(frame, size) ? size_t(frame[IP] & 15) * 4 : 0;
  if (header == 20 && frame[IP + 9] == 17 && size >= DHCP && Get(frame + UDP + 2, 2) == 67) return Dhcp(frame, size);
  const bool arp = size >= 42 && type == 0x0806;
  if (arp && Get(frame + 20, 2) == 1 && Get(frame + 38, 4) == SERVER)
  {
    Bytes reply(60);
    std::memcpy(&reply[0], s_mac.data(), 6), std::memcpy(&reply[6], SERVER_MAC.data(), 6);
    std::memcpy(&reply[12], frame + 12, 8), Put(&reply[20], 2, 2);
    std::memcpy(&reply[22], SERVER_MAC.data(), 6), Put(&reply[28], SERVER, 4), std::memcpy(&reply[32], frame + 22, 10);
    return Answer(Now(), std::move(reply));
  }
  // A game can have an address the player gave it
  const uint32_t ip = arp ? Get(frame + 28, 4) : header ? Get(frame + IP + 12, 4) : 0;
  if (ip && ip != s_ip) s_ip = ip, Greet();

  uint8_t data[HEAD + MOST] = {};
  std::memcpy(data, MARK, 6), data[6] = VERSION, data[7] = FRAME;
  std::memcpy(data + HEAD, frame, size);
  size = std::max(size, size_t(60)); // as on a wire
  const bool all = frame[0] & 1;
  for (const Station& each : s_stations)
  {
    if (!Alive(each) || (!all && std::memcmp(frame, each.mac.data(), 6))) continue;
    SendTo(each.at, each.index, data, HEAD + size);
    if (!arp) s_sent = Now();
  }
}

// What came for the console, if anything did
size_t Take(uint8_t* data, size_t size, const sockaddr_in& from, int index, uint8_t* frame)
{
  if (size < HEAD || std::memcmp(data, MARK, 6)) return 0;
  if (data[6] != VERSION)
  {
    if (!s_other_version) Log("warning lan: there is a console here with another version of ps2-pogue, which can't be played with");
    s_other_version = true;
    return 0;
  }
  Mac mac;
  if (data[7] == FRAME)
  {
    if (size < HEAD + LEAST || size > HEAD + MOST) return 0;
    std::memcpy(mac.data(), data + HEAD + 6, 6);
    if (mac == s_mac || (!(data[HEAD] & 1) && std::memcmp(data + HEAD, s_mac.data(), 6))) return 0;
    if (!Find(mac))
    {
      // One that wasn't heard before, or was forgotten: a greeting of its own makes it known
      const auto hello = Greeting(HELLO);
      SendTo(from, index, hello.data(), hello.size());
      return 0;
    }
    Learn(mac, from, index);
    if (!(data[HEAD] & 1) && Get(data + HEAD + 12, 2) != 0x0806) s_heard = Now();
    std::memcpy(frame, data + HEAD, size - HEAD);
    return size - HEAD;
  }
  if (size != GREETING || data[7] > BYE) return 0;
  std::memcpy(mac.data(), data + HEAD, 6);
  if (mac == s_mac)
  {
    if (Get(data + HEAD + 10, 4) != s_instance) Twin();
    return 0;
  }
  if (data[7] == BYE)
  {
    const auto it = std::find_if(s_stations.begin(), s_stations.end(), [&](const Station& each) {
      return each.mac == mac && each.at.sin_addr.s_addr == from.sin_addr.s_addr && each.at.sin_port == from.sin_port; });
    if (it == s_stations.end()) return 0;
    if (Mention()) Log("lan: console %s has gone", Name(mac).c_str());
    s_stations.erase(it);
    return 0;
  }
  const bool is_new = !Find(mac);
  Station* const station = Learn(mac, from, index);
  if (!station) return 0;
  const uint32_t ip = Get(data + HEAD + 6, 4);
  const bool changed = station->ip != ip;
  station->ip = ip;
  if (data[7] == HELLO && (is_new || changed))
  {
    const auto answer = Greeting(ANSWER);
    SendTo(from, index, answer.data(), answer.size());
  }
  return 0;
}

size_t NextReply(uint8_t* frame)
{
  const auto it = std::find_if(s_replies.begin(), s_replies.end(), [](const Reply& each) { return each.due <= Now(); });
  if (it == s_replies.end()) return 0;
  Reply reply = std::move(*it);
  s_replies.erase(it);
  if (reply.offer)
  {
    if (Taken(s_ip))
    {
      while (Taken(s_ip)) s_ip = Guess();
      Greet();
    }
    reply.frame = DhcpReply(reply.frame.data(), 2);
  }
  std::memcpy(frame, reply.frame.data(), reply.frame.size());
  return reply.frame.size();
}

// Gran Turismo 4 goes on with its race for each step it has everybody's part of, and there are 60 a second (or 50, as pictures). It doesn't
// look at the clock: with others very near the race would go a third faster. So a step comes when it is its turn, and
// a hold-up is made up for as far as EARLY. Gives how long to wait, in milliseconds
uint64_t Turn(const uint8_t* frame, size_t size)
{
  constexpr size_t STEP = UDP + 8;
  constexpr uint64_t EARLY = 500, LONGEST = 100, FORGET = 2000;
  if (size < STEP + 16 || !IsIp(frame, size) || frame[IP] != 0x45 || frame[IP + 9] != 17 || Get(frame + UDP, 4) != 0x13881388) return 0;
  if (!(frame[STEP + 1] & 0x80) || Get(frame + STEP + 2, 2) != 0x4470) return 0;
  const uint32_t ip = Get(frame + IP + 12, 4);
  const uint16_t step = uint16_t(frame[STEP + 6] | frame[STEP + 7] << 8);
  const uint64_t now = Now();
  const double rate = GetVerticalFrequency();
  if (!(rate >= 40 && rate <= 80)) return 0;
  s_races.erase(std::remove_if(s_races.begin(), s_races.end(), [&](const Race& each) { return now - each.seen > FORGET; }), s_races.end());
  auto race = std::find_if(s_races.begin(), s_races.end(), [&](const Race& each) { return each.ip == ip; });
  if (race == s_races.end())
  {
    if (s_races.size() >= STATIONS) return 0;
    s_races.push_back({ip, step, step, now, now});
    return 0;
  }
  race->seen = now;
  const int16_t further = int16_t(step - race->newest);
  if (further <= 0 && further > -600) return 0; // once more
  if (further <= 0 || further > 600)
  {
    *race = {ip, step, step, now, now}; // another race
    return 0;
  }
  race->newest = step;
  const uint64_t due = race->begun + uint64_t(uint16_t(step - race->first) * 1000 / rate);
  // A slow race isn't made up for later, and the numbers start again after 65535
  if (due + EARLY < now || uint16_t(step - race->first) > 30'000) race->first = step, race->begun = now - std::min(EARLY, now - std::min(now, due));
  return due > now ? std::min(due - now, LONGEST) : 0;
}

// Waits for the next frame for the console: for long only while the game doesn't use the network
size_t Receive(uint8_t* frame)
{
  for (const uint64_t until = Now() + 100;;)
  {
    pollfd files[2] = {};
    uint64_t next = until;
    bool used;
    {
      std::lock_guard lock(s_lock);
      used = s_socket >= 0;
      if (s_closing || (used && Now() >= until)) return 0;
      if (const size_t size = NextReply(frame)) return size;
      if (s_socket >= 0)
      {
        if (Now() - s_greeted >= GREET_EVERY) Greet();
        Search();
        Ask();
        next = std::min(next, s_greeted + GREET_EVERY);
        for (const Reply& each : s_replies) next = std::min(next, each.due);
      }
      files[0] = {s_wake, POLLIN, 0}, files[1] = {s_socket, POLLIN, 0};
    }
    const uint64_t now = Now();
    if (poll(files, 2, !used ? -1 : next > now ? int(next - now) : 0) <= 0) continue;
    if (files[0].revents)
    {
      uint64_t count;
      [[maybe_unused]] const ssize_t got = read(files[0].fd, &count, sizeof count);
    }
    if (!(files[1].revents & POLLIN)) continue;
    uint8_t data[2048];
    sockaddr_in from{};
    iovec part = {data, sizeof data};
    alignas(cmsghdr) char control[256];
    msghdr message{};
    message.msg_name = &from, message.msg_namelen = sizeof from;
    message.msg_iov = &part, message.msg_iovlen = 1;
    message.msg_control = control, message.msg_controllen = sizeof control;
    const ssize_t size = recvmsg(files[1].fd, &message, MSG_DONTWAIT);
    if (size <= 0 || message.msg_flags & MSG_TRUNC || from.sin_family != AF_INET) continue;
    int index = 0;
    for (cmsghdr* head = CMSG_FIRSTHDR(&message); head; head = CMSG_NXTHDR(&message, head))
      if (head->cmsg_level == IPPROTO_IP && head->cmsg_type == IP_PKTINFO)
      {
        in_pktinfo info;
        std::memcpy(&info, CMSG_DATA(head), sizeof info);
        index = info.ipi_ifindex;
      }
    std::lock_guard lock(s_lock);
    const size_t taken = Take(data, size_t(size), from, index, frame);
    if (!taken) continue;
    const uint64_t wait = Turn(frame, taken);
    if (!wait || s_replies.size() >= 64) return taken;
    s_replies.push_back({Now() + wait, Bytes(frame, frame + taken), false});
  }
}

void ForGame(uint8_t* frame, size_t size)
{
  std::lock_guard lock(s_lock);
  Swap(frame, size);
}

void Start()
{
  std::lock_guard lock(s_lock);
  s_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  s_tried = s_closing = false;
  if (s_used) Open(); // in a loaded state
}

// Nothing is waited for any more
void Close()
{
  std::lock_guard lock(s_lock);
  s_closing = true;
  Wake();
}

// No thread uses it any more
void Finish()
{
  std::lock_guard lock(s_lock);
  if (s_socket >= 0)
  {
    const auto bye = Greeting(BYE);
    for (const Station& each : s_stations) SendTo(each.at, each.index, bye.data(), bye.size());
    peers_stop();
    close(s_socket);
  }
  if (s_wake >= 0) close(s_wake);
  s_socket = s_wake = -1;
  s_stations.clear(), s_computers.clear(), s_replies.clear(), s_races.clear();
}

} // namespace

void Identify(const std::string& game)
{
  // A number of this data folder's own, and what tells apart its copies: the computer, where it is, and the game, as two can run at once
  std::error_code error;
  s_file = DataFolder() / "lan";
  auto number = ReadFile(s_file, 16);
  if (!number || number->size() != 16)
  {
    std::array<uint8_t, 16> fresh{};
    if (getrandom(fresh.data(), fresh.size(), 0) != ssize_t(fresh.size())) Put(fresh.data(), uint32_t(Now()), 4);
    WriteFile(s_file, fresh.data(), fresh.size());
    number.emplace(fresh.begin(), fresh.end());
  }
  uint64_t hash = Hash(number->data(), number->size());
  if (const auto computer = ReadFile("/etc/machine-id", 256)) hash = Hash(computer->data(), computer->size(), hash);
  const std::string place = fs::weakly_canonical(DataFolder(), error).string() + '\n' + game;
  hash = Hash(place.data(), place.size(), hash);
  s_game_mac = s_mac = {0x00, 0x04, 0x1F, uint8_t(hash), uint8_t(hash >> 8), uint8_t(hash >> 16)};
  if (getrandom(&s_instance, sizeof s_instance, 0) != sizeof s_instance) s_instance = uint32_t(Now()) ^ uint32_t(getpid());
}

std::vector<uint8_t> Adapter()
{
  const auto* const all = reinterpret_cast<const uint8_t*>(&dev9);
  return s_used ? Bytes(all, all + sizeof dev9) : Bytes();
}

void SetAdapter(const std::vector<uint8_t>& saved)
{
  const bool use = saved.size() == sizeof dev9 && EmuConfig.DEV9.EthEnable;
  if (!use && !s_used) return;
  Log("lan: the adapter is as it was in the state");
  DEV9close(), DEV9shutdown(), DEV9init();
  if (use)
  {
    const dev9Struct now = dev9;
    std::memcpy(static_cast<void*>(&dev9), saved.data(), sizeof dev9);
    dev9.ata = now.ata, dev9.eeprom = now.eeprom, dev9.dma_iop_ptr = nullptr;
    // Whatever is in the file, these are places in the adapter's own memory
    dev9.rxbdi %= SMAP_BD_SIZE / 8, dev9.txbdi %= SMAP_BD_SIZE / 8;
    dev9.rxfifo_wr_ptr %= sizeof dev9.rxfifo, dev9.txfifo_rd_ptr %= sizeof dev9.txfifo;
    dev9Ru32(SMAP_R_TXFIFO_WR_PTR) %= sizeof dev9.txfifo;
    dev9.eeprom_address %= 32;
    const int64_t unread = int64_t(dev9.fifo_bytes_write) - dev9.fifo_bytes_read;
    if (dev9.fifo_bytes_read < 0 || unread < 0 || unread > SPD_DBUF_AVAIL_MAX * 512) dev9.fifo_bytes_read = dev9.fifo_bytes_write = 0;
  }
  s_used = use;
  DEV9open();
}

bool Linked()
{
  const uint64_t now = Now(), sent = s_sent, heard = s_heard;
  return sent && heard && now - sent < TALKING && now - heard < TALKING;
}

} // namespace pogue::lan

using namespace pogue;

PCAPAdapter::PCAPAdapter()
{
  PacketReader::MAC_Address mac;
  std::memcpy(&mac, lan::s_mac.data(), 6);
  SetMACAddress(&mac);
  lan::Start();
}
PCAPAdapter::~PCAPAdapter() { lan::Finish(); }
bool PCAPAdapter::blocks() { return true; }
bool PCAPAdapter::isInitialised() { return lan::s_wake >= 0; }
bool PCAPAdapter::recv(NetPacket* packet)
{
  uint8_t* const frame = reinterpret_cast<uint8_t*>(packet->buffer);
  packet->size = int(lan::Receive(frame));
  if (packet->size) lan::ForGame(frame, size_t(packet->size));
  return packet->size > 0;
}
bool PCAPAdapter::send(NetPacket* packet)
{
  lan::Send(reinterpret_cast<uint8_t*>(packet->buffer), size_t(std::max(packet->size, 0)));
  return true;
}
void PCAPAdapter::reloadSettings() {}
void PCAPAdapter::close() { lan::Close(); }
std::vector<AdapterEntry> PCAPAdapter::GetAdapters() { return {}; }
AdapterOptions PCAPAdapter::GetAdapterOptions() { return AdapterOptions::None; }
