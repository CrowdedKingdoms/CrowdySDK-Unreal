#pragma once

/// Umbrella header for the CrowdyCPP SDK.
///
/// Layers:
///   crowdy::CrowdyClient        — GraphQL surface (auth, portal, world data,
///                                 ck-exec, teams/channels, admin, operator)
///   crowdy::replication         — native UDP replication client
///   crowdy::session             — world session layer (actors, chunks, inboxes)
///   crowdy::kit                 — Game Kit (the starter hubs' clients, social helpers, wire codecs)

#include "crowdy/client.hpp"
#include "crowdy/version.hpp"
#include "crowdy/domains/admin.hpp"
#include "crowdy/domains/sign_in_line.hpp"
#include "crowdy/game_session.hpp"
#include "crowdy/generated/enums.hpp"
#ifndef CROWDY_NO_EXCEPTIONS
#include "crowdy/kit/kit.hpp"
#include "crowdy/player_host/player_host.hpp"
#endif
#include "crowdy/replication/connection.hpp"
#include "crowdy/replication/fleet_session.hpp"
#include "crowdy/session/codec.hpp"
#include "crowdy/session/durable.hpp"
#include "crowdy/session/world_session.hpp"
#include "crowdy/studio/layout.hpp"
#ifndef CROWDY_NO_EXCEPTIONS
#include "crowdy/studio/controller.hpp"
#include "crowdy/studio/diagnostics.hpp"
#include "crowdy/studio/editor.hpp"
#include "crowdy/studio/github.hpp"
#include "crowdy/studio/github_layout.hpp"
#include "crowdy/studio/integration.hpp"
#include "crowdy/studio/runtime.hpp"
#endif
#include "crowdy/world.hpp"
