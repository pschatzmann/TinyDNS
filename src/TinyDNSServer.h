/**
 * @file TinyDNSServer.h
 * @brief Caching DNS server (UDP and TCP) for Arduino, backed by an LRU cache.
 *
 * Accepts DNS queries on a stream Client (e.g. a WiFiClient obtained from
 * a WiFiServer listening on port 53) or a UDP object, answers A/AAAA
 * questions from an LRU cache and forwards cache misses to an upstream TinyDNSClient.
 *
 * @author Phil Schatzmann
 */
#pragma once

#include <Arduino.h>
#include <Client.h>
#include <Udp.h>
#include <string.h>

#include "TinyDNSBlocklist.h"
#include "TinyDNSClient.h"
#include "TinyDNSLRUCache.h"

#ifndef TINY_DNS_CACHE_SIZE
#define TINY_DNS_CACHE_SIZE 16
#endif

#ifndef TINY_DNS_MAX_TTL
#define TINY_DNS_MAX_TTL 3600
#endif

#ifndef TINY_DNS_BLOCK_TTL
#define TINY_DNS_BLOCK_TTL 60
#endif

/**
 * @brief How TinyDNSServer answers queries for blocked names.
 */
enum class TinyDNSBlockPolicy : uint8_t {
  /// A queries get the sinkhole address (see setSinkholeAddress()); other
  /// types get NOERROR with no answer (NODATA).
  Sinkhole = 0,
  /// NXDOMAIN for every query type.
  NXDomain,
  /// REFUSED for every query type.
  Refused,
};

/**
 * @brief A static name-to-IPv4 mapping served authoritatively by
 * TinyDNSServer, ahead of the cache and upstream lookups.
 */
struct TinyDNSHost {
  const char *name;  ///< Hostname (case-insensitive), e.g. "esp32.local".
  IPAddress ip;      ///< IPv4 address returned for A queries.
};

/**
 * @brief What TinyDNSServer does after the query callback returns.
 */
enum class TinyDNSQueryAction : uint8_t {
  /// Not handled: go on with blocklist, host table, cache and upstream.
  Continue = 0,
  /// Reply with the address set on the query. If none was set for the
  /// requested type, reply NOERROR with no answer (NODATA).
  Answer,
  /// Treat the name as blocked, using the server's block policy.
  Block,
  /// Reply that the name does not exist.
  NXDomain,
};

/**
 * @brief A query as passed to the callback set with
 * TinyDNSServer::setCallback(). Valid only during the call.
 */
class TinyDNSQuery {
 public:
  TinyDNSQuery(const char *name, uint16_t qtype) : name_(name), qtype_(qtype) {}

  /** @brief Requested hostname, in the upper/lower case the client sent. */
  const char *name() const { return name_; }
  /** @brief DNS QTYPE, e.g. 1 = A, 28 = AAAA, 65 = HTTPS. */
  uint16_t type() const { return qtype_; }
  bool isA() const { return qtype_ == 1; }
  bool isAAAA() const { return qtype_ == 28; }

  /** @brief Set the IPv4 address used to answer A queries. */
  void setAddress(IPAddress ip) {
    for (int k = 0; k < 4; k++) v4_[k] = ip[k];
    hasV4_ = true;
  }
  /** @brief Set the IPv6 address (16 bytes, copied) for AAAA queries. */
  void setAddressV6(const uint8_t ip[16]) {
    memcpy(v6_, ip, sizeof(v6_));
    hasV6_ = true;
  }
  /** @brief TTL of the answer, in seconds. Default 60. */
  void setTtl(uint32_t seconds) { ttl_ = seconds; }

 protected:
  friend class TinyDNSServer;
  const char *name_;
  uint16_t qtype_;
  uint32_t ttl_ = 60;
  bool hasV4_ = false;
  bool hasV6_ = false;
  uint8_t v4_[4];
  uint8_t v6_[16];
};

/**
 * @brief Query callback, see TinyDNSServer::setCallback().
 * @param query The query; set an address on it before returning Answer.
 * @param context The pointer passed to setCallback().
 */
using TinyDNSQueryCallback = TinyDNSQueryAction (*)(TinyDNSQuery &query,
                                                    void *context);

/**
 * @brief Caching DNS server that answers queries from an LRU cache and
 * forwards misses to an upstream TinyDNSClient.
 *
 * Usage: accept a connection on a server socket and pass the client to
 * handle(), and/or pass a UDP object listening on port 53 to handle() from
 * loop(). Each call reads at most one query and writes one response. Both
 * transports can be served by the same instance and share its cache.
 * The upstream client must use a different Client or UDP object than the
 * incoming side, and must outlive this server.
 *
 * Queries pass through these steps until one answers: the optional callback
 * (setCallback()), the blocklist, the static host table, the cache, upstream.
 *
 * Entries of the optional host table (see the constructors) are answered
 * without touching the cache or the upstream server. The host table array must outlive this server.
 */
class TinyDNSServer {
 public:
  using Cache = TinyDNSLRUCache;

  /**
   * @brief Create a server that forwards cache misses to @p upstream.
   * @param upstream Client used for cache misses. Must outlive this server.
   */
  explicit TinyDNSServer(TinyDNSClient &upstream) : upstream_(upstream) {}

  /**
   * @brief Create a server with a static host table.
   * @param upstream Client used for cache misses. Must outlive this server.
   * @param hosts Array of name/IPv4 pairs. Must outlive this server.
   * @param count Number of entries in @p hosts.
   */
  TinyDNSServer(TinyDNSClient &upstream, const TinyDNSHost *hosts, size_t count)
      : upstream_(upstream), hosts_(hosts), hostCount_(count) {}

  /**
   * @brief Create a server with a static host table declared as an array.
   * Example: `TinyDNSHost hosts[] = {{"esp32.local", IPAddress(192,168,1,10)}};`
   * @param upstream Client used for cache misses. Must outlive this server.
   * @param hosts Array of name/IPv4 pairs. Must outlive this server.
   */
  template <size_t N>
  TinyDNSServer(TinyDNSClient &upstream, const TinyDNSHost (&hosts)[N])
      : upstream_(upstream), hosts_(hosts), hostCount_(N) {}

  /**
   * @brief Replace the static host table.
   * @param hosts Array of name/IPv4 pairs. Must outlive this server.
   * @param count Number of entries in @p hosts.
   */
  void setHosts(const TinyDNSHost *hosts, size_t count) {
    hosts_ = hosts;
    hostCount_ = count;
  }

  /**
   * @brief Set an optional callback that sees every valid query first, before
   * the blocklist, host table, cache and upstream.
   *
   * It is called for all query types, and its answers are not cached. Keep it
   * short: the server handles one query at a time. It must not call handle().
   * @param callback Function to call, or nullptr to remove it. A lambda
   * without captures also works.
   * @param context Passed unchanged to the callback.
   */
  void setCallback(TinyDNSQueryCallback callback, void *context = nullptr) {
    callback_ = callback;
    callbackContext_ = context;
  }

  /**
   * @brief The blocklist and allowlist checked before the host table, the
   * cache and upstream. Add rules with blockDomain(), allowDomain() or
   * loadHosts().
   */
  TinyDNSBlocklist &blocklist() { return blocklist_; }
  const TinyDNSBlocklist &blocklist() const { return blocklist_; }

  /** @brief Choose how blocked names are answered. Default: Sinkhole. */
  void setBlockPolicy(TinyDNSBlockPolicy policy) { blockPolicy_ = policy; }
  TinyDNSBlockPolicy blockPolicy() const { return blockPolicy_; }

  /**
   * @brief IPv4 address returned for blocked A queries under the Sinkhole
   * policy. Default 0.0.0.0, which makes the browser fail fast.
   */
  void setSinkholeAddress(IPAddress ip) {
    for (int k = 0; k < 4; k++) sinkhole_[k] = ip[k];
  }

  /** @brief TTL of sinkhole answers, in seconds. Default 60. */
  void setSinkholeTtl(uint32_t seconds) { sinkholeTtl_ = seconds; }

  /** @brief Number of queries answered by the blocking policy. */
  uint32_t blockedCount() const { return blocked_; }

  /** @brief Timeout for reading a query from the incoming client, in ms. */
  void setTimeout(uint32_t timeoutMs) { timeoutMs_ = timeoutMs; }

  /** @brief Upper bound applied to cached record TTLs, in seconds. */
  void setMaxTtl(uint32_t seconds) { maxTtl_ = seconds; }

  /** @brief Drop all cached records. */
  void clearCache() { cache_.clear(); }

  /**
   * @brief Allocate the cache. Call from setup(), after PSRAM is ready.
   * @param entries Number of cache entries.
   * @return true if the cache was allocated.
   */
  bool begin(size_t entries = TINY_DNS_CACHE_SIZE) { return cache_.begin(entries); }

  /**
   * @brief Reallocate the cache with a new number of entries (drops all
   * cached records). Uses PSRAM on ESP32 boards that have it.
   * @return true if the new cache was allocated.
   */
  bool setCacheCapacity(size_t entries) { return cache_.resize(entries); }

  /** @brief Number of records currently cached. */
  size_t cacheSize() const { return cache_.size(); }

  /** @brief Maximum number of records the cache can hold. */
  size_t cacheCapacity() const { return cache_.capacity(); }

  /** @brief Number of queries answered from the cache. */
  uint32_t cacheHits() const { return hits_; }

  /** @brief Number of queries that required an upstream lookup. */
  uint32_t cacheMisses() const { return misses_; }

  /**
   * @brief Read one DNS query from @p client and send the response.
   * @param client Connected stream client carrying a TCP-framed query.
   * @return true if a response was sent, false if the query could not be
   * read or answered.
   */
  bool handle(Client &client) {
    uint32_t deadline = millis() + timeoutMs_;

    uint8_t lenPrefix[2];
    if (!readExact(client, lenPrefix, 2, deadline)) return false;
    size_t msgLen = ((size_t)lenPrefix[0] << 8) | lenPrefix[1];
    if (msgLen < 12 || msgLen > sizeof(query_)) return false;
    if (!readExact(client, query_, msgLen, deadline)) return false;

    size_t len = processQuery(msgLen);
    if (len == 0) return false;
    uint8_t outPrefix[2] = {(uint8_t)(len >> 8), (uint8_t)(len & 0xFF)};
    size_t written = client.write(outPrefix, 2);
    written += client.write(reply_, len);
    client.flush();
    return written == len + 2;
  }

  /**
   * @brief Answer one pending DNS query received over UDP, if any.
   *
   * Returns immediately when no datagram is waiting, so call it from every
   * loop(). Call udp.begin(53) once in setup().
   * @param udp Listening UDP object. Must not be the one used by upstream.
   * @return true if a response was sent, false if there was no query or it
   * could not be answered.
   */
  bool handle(UDP &udp) {
    size_t msgLen = TinyDNSClient::readDatagram(udp, query_, sizeof(query_));
    if (msgLen < 12) return false;
    IPAddress peer = udp.remoteIP();
    uint16_t peerPort = udp.remotePort();

    size_t len = processQuery(msgLen);
    if (len == 0) return false;
    if (!udp.beginPacket(peer, peerPort)) return false;
    size_t written = udp.write(reply_, len);
    return udp.endPacket() && written == len;
  }

 protected:
  static const uint16_t kTypeA = 1;      ///< DNS QTYPE for A records.
  static const uint16_t kTypeAAAA = 28;  ///< DNS QTYPE for AAAA records.

  static const uint8_t RCODE_OK = 0;
  static const uint8_t RCODE_FORMERR = 1;
  static const uint8_t RCODE_SERVFAIL = 2;
  static const uint8_t RCODE_NXDOMAIN = 3;
  static const uint8_t RCODE_NOTIMP = 4;
  static const uint8_t RCODE_REFUSED = 5;

  TinyDNSClient &upstream_;
  Cache cache_;
  TinyDNSBlocklist blocklist_;
  TinyDNSBlockPolicy blockPolicy_ = TinyDNSBlockPolicy::Sinkhole;
  uint8_t sinkhole_[4] = {0, 0, 0, 0};
  uint32_t sinkholeTtl_ = TINY_DNS_BLOCK_TTL;
  const TinyDNSHost *hosts_ = nullptr;
  size_t hostCount_ = 0;
  TinyDNSQueryCallback callback_ = nullptr;
  void *callbackContext_ = nullptr;
  uint32_t timeoutMs_ = TINY_DNS_DEFAULT_TIMEOUT_MS;
  uint32_t maxTtl_ = TINY_DNS_MAX_TTL;
  uint32_t hits_ = 0;
  uint32_t misses_ = 0;
  uint32_t blocked_ = 0;
  uint8_t query_[TINY_DNS_MAX_PACKET_SIZE];  ///< Incoming query buffer.
  uint8_t reply_[TINY_DNS_MAX_PACKET_SIZE];  ///< Outgoing response buffer.

  /**
   * @brief Answer the query in query_, whichever transport it came from.
   * @param msgLen Length of the query message, at least 12.
   * @return Length of the response placed in reply_, or 0 to send nothing.
   */
  size_t processQuery(size_t msgLen) {
    uint16_t id = ((uint16_t)query_[0] << 8) | query_[1];
    if (query_[2] & 0x80) return 0;  // not a query, ignore
    uint8_t opcode = (query_[2] >> 3) & 0x0F;
    uint16_t qdcount = ((uint16_t)query_[4] << 8) | query_[5];

    if (opcode != 0) return buildReply(id, RCODE_NOTIMP, 0, 0, nullptr, 0, 0);
    if (qdcount != 1) return buildReply(id, RCODE_FORMERR, 0, 0, nullptr, 0, 0);

    char name[Cache::kMaxNameLen];
    uint16_t qtype = 0;
    size_t qEnd = 0;
    if (!parseQuestion(msgLen, name, sizeof(name), qtype, qEnd)) {
      return buildReply(id, RCODE_FORMERR, 0, 0, nullptr, 0, 0);
    }
    size_t questionLen = qEnd - 12;

    if (callback_) {
      TinyDNSQuery query(name, qtype);
      switch (callback_(query, callbackContext_)) {
        case TinyDNSQueryAction::Answer:
          if (query.isA() && query.hasV4_) {
            return buildReply(id, RCODE_OK, questionLen, qtype, query.v4_, 4,
                              query.ttl_);
          }
          if (query.isAAAA() && query.hasV6_) {
            return buildReply(id, RCODE_OK, questionLen, qtype, query.v6_, 16,
                              query.ttl_);
          }
          return buildReply(id, RCODE_OK, questionLen, qtype, nullptr, 0, 0);
        case TinyDNSQueryAction::Block:
          blocked_++;
          return buildBlocked(id, questionLen, qtype);
        case TinyDNSQueryAction::NXDomain:
          return buildReply(id, RCODE_NXDOMAIN, questionLen, qtype, nullptr, 0, 0);
        case TinyDNSQueryAction::Continue:
          break;
      }
    }

    // Blocklist before all other sources, for every QTYPE, so HTTPS/SVCB records of a blocked
    // name cannot bypass the sinkhole. Allowlisted names fall through.
    if (blocklist_.check(name) == TinyDNSBlockAction::Block) {
      blocked_++;
      return buildBlocked(id, questionLen, qtype);
    }

    if (qtype != kTypeA && qtype != kTypeAAAA) {
      return buildReply(id, RCODE_NOTIMP, questionLen, qtype, nullptr, 0, 0);
    }

    // Static host table: authoritative, bypasses cache and upstream
    const TinyDNSHost *host = findHost(name);
    if (host) {
      if (qtype == kTypeA) {
        uint8_t ip4[4] = {host->ip[0], host->ip[1], host->ip[2], host->ip[3]};
        return buildReply(id, RCODE_OK, questionLen, qtype, ip4, 4, maxTtl_);
      }
      // Host exists but has no IPv6 address: NODATA (NOERROR, no answer)
      return buildReply(id, RCODE_OK, questionLen, qtype, nullptr, 0, 0);
    }

    // Cache lookup
    uint32_t now = millis();
    const Cache::Entry *e = cache_.get(name, qtype, now);
    if (e) {
      hits_++;
      uint32_t remaining = (uint32_t)(e->expiresMs - now) / 1000UL;
      return buildReply(id, RCODE_OK, questionLen, qtype, e->rdata,
                       e->rdlen, remaining);
    }

    // Cache miss: ask upstream
    misses_++;
    uint8_t rdata[16];
    uint8_t rdlen = 0;
    bool ok = false;
    if (qtype == kTypeA) {
      IPAddress ip;
      ok = upstream_.resolve(name, ip);
      if (ok) {
        for (int k = 0; k < 4; k++) rdata[k] = ip[k];
        rdlen = 4;
      }
    } else {
      ok = upstream_.resolveV6(name, rdata);
      if (ok) rdlen = 16;
    }

    if (!ok) {
      uint8_t rcode = upstream_.lastResult() == DNSResult::NotFound
                          ? RCODE_NXDOMAIN
                          : RCODE_SERVFAIL;
      return buildReply(id, rcode, questionLen, qtype, nullptr, 0, 0);
    }

    uint32_t ttl = upstream_.lastTtl();
    if (ttl > maxTtl_) ttl = maxTtl_;
    if (ttl > 0) {
      cache_.put(name, qtype, rdata, rdlen, millis() + ttl * 1000UL);
    }
    return buildReply(id, RCODE_OK, questionLen, qtype, rdata, rdlen, ttl);
  }

  /**
   * @brief Find a static host entry by name (case-insensitive).
   * @return Pointer to the matching entry, or nullptr.
   */
  const TinyDNSHost *findHost(const char *name) const {
    if (!hosts_) return nullptr;
    for (size_t i = 0; i < hostCount_; i++) {
      const char *a = hosts_[i].name;
      const char *b = name;
      if (!a) continue;
      while (*a && *b && lowerChar(*a) == lowerChar(*b)) {
        a++;
        b++;
      }
      if (*a == 0 && *b == 0) return &hosts_[i];
    }
    return nullptr;
  }

  static char lowerChar(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

  /**
   * @brief Block until @p n bytes are read or the deadline passes.
   */
  static bool readExact(Client &client, uint8_t *dst, size_t n, uint32_t deadline) {
    size_t got = 0;
    while (got < n) {
      int avail = client.available();
      if (avail > 0) {
        int r = client.read(dst + got, n - got);
        if (r > 0) got += r;
      } else if (!client.connected()) {
        return false;
      }
      if (got < n && (int32_t)(millis() - deadline) >= 0) return false;
    }
    return true;
  }

  /**
   * @brief Decode the single question of the query in query_.
   * @param msgLen Length of the query message.
   * @param name Receives the dotted, NUL-terminated hostname.
   * @param nameCap Capacity of @p name.
   * @param qtype Receives the QTYPE.
   * @param qEnd Receives the offset just past the question.
   * @return true on success.
   */
  bool parseQuestion(size_t msgLen, char *name, size_t nameCap, uint16_t &qtype,
                     size_t &qEnd) const {
    size_t pos = 12;
    size_t nlen = 0;
    while (true) {
      if (pos >= msgLen) return false;
      uint8_t l = query_[pos];
      if (l == 0) {
        pos++;
        break;
      }
      if ((l & 0xC0) || l > 63) return false;  // compression not expected here
      if (pos + 1 + l > msgLen) return false;
      if (nlen + l + 1 >= nameCap) return false;
      if (nlen > 0) name[nlen++] = '.';
      memcpy(name + nlen, query_ + pos + 1, l);
      nlen += l;
      pos += 1 + l;
    }
    if (nlen == 0) return false;
    name[nlen] = 0;
    if (pos + 4 > msgLen) return false;
    qtype = ((uint16_t)query_[pos] << 8) | query_[pos + 1];
    qEnd = pos + 4;
    return true;
  }

  /**
   * @brief Answer a query for a blocked name according to blockPolicy_.
   */
  size_t buildBlocked(uint16_t id, size_t questionLen, uint16_t qtype) {
    switch (blockPolicy_) {
      case TinyDNSBlockPolicy::NXDomain:
        return buildReply(id, RCODE_NXDOMAIN, questionLen, qtype, nullptr, 0, 0);
      case TinyDNSBlockPolicy::Refused:
        return buildReply(id, RCODE_REFUSED, questionLen, qtype, nullptr, 0, 0);
      case TinyDNSBlockPolicy::Sinkhole:
      default:
        if (qtype == kTypeA) {
          return buildReply(id, RCODE_OK, questionLen, qtype, sinkhole_, 4,
                           sinkholeTtl_);
        }
        // AAAA and other types: the sinkhole has no IPv6 address, so NODATA
        return buildReply(id, RCODE_OK, questionLen, qtype, nullptr, 0, 0);
    }
  }

  /**
   * @brief Build a response message in reply_ (no TCP length prefix).
   * @param questionLen Bytes of question to echo from query_ (0 = none).
   * @param rdata Answer RDATA, or nullptr for no answer section.
   * @return Length of the message.
   */
  size_t buildReply(uint16_t id, uint8_t rcode, size_t questionLen,
                    uint16_t qtype, const uint8_t *rdata, uint8_t rdlen,
                    uint32_t ttl) {
    bool hasAnswer = questionLen > 0 && rdata != nullptr && rdlen > 0;
    size_t pos = 0;

    reply_[pos++] = id >> 8;
    reply_[pos++] = id & 0xFF;
    reply_[pos++] = 0x81;                    // QR=1 (response), RD=1
    reply_[pos++] = 0x80 | (rcode & 0x0F);   // RA=1, RCODE
    reply_[pos++] = 0x00;
    reply_[pos++] = questionLen > 0 ? 1 : 0;  // QDCOUNT
    reply_[pos++] = 0x00;
    reply_[pos++] = hasAnswer ? 1 : 0;        // ANCOUNT
    reply_[pos++] = 0x00;
    reply_[pos++] = 0x00;                    // NSCOUNT
    reply_[pos++] = 0x00;
    reply_[pos++] = 0x00;                    // ARCOUNT

    if (questionLen > 0) {
      memcpy(reply_ + pos, query_ + 12, questionLen);
      pos += questionLen;
    }

    if (hasAnswer) {
      reply_[pos++] = 0xC0;  // name: pointer to question at offset 12
      reply_[pos++] = 0x0C;
      reply_[pos++] = qtype >> 8;
      reply_[pos++] = qtype & 0xFF;
      reply_[pos++] = 0x00;  // CLASS = IN
      reply_[pos++] = 0x01;
      reply_[pos++] = (uint8_t)(ttl >> 24);
      reply_[pos++] = (uint8_t)(ttl >> 16);
      reply_[pos++] = (uint8_t)(ttl >> 8);
      reply_[pos++] = (uint8_t)(ttl & 0xFF);
      reply_[pos++] = 0x00;  // RDLENGTH
      reply_[pos++] = rdlen;
      memcpy(reply_ + pos, rdata, rdlen);
      pos += rdlen;
    }

    return pos;
  }
};
