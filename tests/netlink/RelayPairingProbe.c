// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Drives libjuice's own pairing code for RelayPairingTests.cpp: an agent that never gathers (so nothing is sent and
// libjuice's connection locks are no-ops) gets one relayed local candidate, with the TURN entry it would come from, and
// a remote description; the pairs libjuice then makes from the relayed candidate are listed. C, because it reads
// libjuice's internal agent state (src/agent.h).
#include "addr.h"
#include "agent.h"
#include "ice.h"

#include <stdio.h>
#include <string.h>

/**
 * The pairs from a relayed local candidate at relayed_host:relayed_port, one "address:port\n" line per remote end.
 */
int scfa_relay_pairing_probe(
  const char* relayed_host,
  const char* relayed_port,
  const char* remote_sdp,
  int relayed_first,
  const char* prflx_host,
  const char* prflx_port,
  char* out,
  size_t out_size
)
{
  if (out_size > 0) {
    out[0] = '\0';
  }
  juice_config_t config;
  memset(&config, 0, sizeof(config));
  config.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
  juice_agent_t* agent = juice_create(&config);
  if (agent == NULL) {
    return -1;
  }
  addr_record_t relayed;
  if (
    addr_resolve(relayed_host, relayed_port, SOCK_DGRAM, &relayed, 1) < 1 ||
    agent->entries_count >= MAX_STUN_ENTRIES_COUNT
  ) {
    juice_destroy(agent);
    return -1;
  }
  // The TURN entry a relayed candidate belongs to (agent_add_candidate_pair looks it up by its relayed address).
  agent_stun_entry_t* relay = agent->entries + agent->entries_count++;
  memset(relay, 0, sizeof(*relay));
  relay->type = AGENT_STUN_ENTRY_TYPE_RELAY;
  relay->state = AGENT_STUN_ENTRY_STATE_SUCCEEDED;
  relay->relayed = relayed;

  int failed = 0;
  if (relayed_first) {
    failed |= agent_add_local_relayed_candidate(agent, &relayed) != 0;
    failed |= juice_set_remote_description(agent, remote_sdp) != JUICE_ERR_SUCCESS;
  } else {
    failed |= juice_set_remote_description(agent, remote_sdp) != JUICE_ERR_SUCCESS;
    failed |= agent_add_local_relayed_candidate(agent, &relayed) != 0;
  }
  if (prflx_host != NULL) {
    addr_record_t prflx;
    failed |= addr_resolve(prflx_host, prflx_port, SOCK_DGRAM, &prflx, 1) < 1;
    failed |= !failed &&
      agent_add_remote_reflexive_candidate(agent, ICE_CANDIDATE_TYPE_PEER_REFLEXIVE, 1862270975, &prflx) != 0;
  }

  int count = 0;
  size_t used = 0;
  for (int i = 0; !failed && i < agent->candidate_pairs_count; ++i) {
    const ice_candidate_pair_t* pair = agent->candidate_pairs + i;
    if (pair->local == NULL || pair->local->type != ICE_CANDIDATE_TYPE_RELAYED) {
      continue;
    }
    char remote[ADDR_MAX_STRING_LEN];
    if (addr_record_to_string(&pair->remote->resolved, remote, sizeof(remote)) < 0) {
      continue;
    }
    const int n = snprintf(out + used, out_size - used, "%s\n", remote);
    if (n > 0 && (size_t)n < out_size - used) {
      used += (size_t)n;
    }
    ++count;
  }
  juice_destroy(agent);
  return failed ? -1 : count;
}
