# CrowdySDK for Unreal Engine 5

CrowdySDK is a multiplayer networking and state-management plugin for Unreal Engine 5, built for
games with large numbers of concurrent players. It connects your project to the Crowded Kingdoms
platform and gives you a small C++ and Blueprint surface for real-time replication, server-owned
gameplay state, voice, teams, channels, and avatars.

**Current version: 2.34.0** (Unreal Engine 5.8 and 5.9).

**Upgrading? Read [MIGRATION.md](MIGRATION.md): every release from 2.24.0 lists what changed and the exact steps to migrate.**

**New in 2.34.0:** Unreal Engine 5.9 support, with crowds animating on 5.9 as on 5.8. 2.34.0 is the last release
that supports Unreal Engine 5.8; later releases require 5.9 or newer, so move to 5.9 before you take the next one.
Avatar app state now accepts only numbers, booleans, plain (non-flags) enums, strings, Date Time, Timespan and structs made of those;
anything else is refused with a warning. A saved sign-in belongs to the backend it was made on. A Make Placed Object
State node with Scale unconnected now outputs (1, 1, 1). CrowdyCPP 0.99.0. Follow MIGRATION.md.

**Earlier releases:** each one's notes are on this repository's
[releases page](https://github.com/CrowdedKingdoms/CrowdySDK-Unreal/releases), in the
[changelog](https://docs.crowdedkingdoms.com/releases/intro) and in
[What's Changed](https://docs.crowdedkingdoms.com/unreal-sdk/guides/whats-changed), and the steps to move from
each one are in [MIGRATION.md](MIGRATION.md).

Full usage docs: **[docs.crowdedkingdoms.com/unreal-sdk](https://docs.crowdedkingdoms.com/unreal-sdk/intro)**

## Branches and releases

| Branch | What it holds |
|---|---|
| `prod` | Released versions only. Every release is a `vX.Y.Z` tag on this branch; install from a tag. |
| `test` | The branch between `dev` and `prod`. |
| `dev` | Everything merged since the last release. Builds, but the docs may describe its newest changes as "unreleased". |

How a change moves: open a pull request. You may merge your own pull request into `dev`.
@Shady-S25 merges into `test` and `prod` on this repository. Anyone else asks an org admin.
Details are in [AGENTS.md](AGENTS.md).

The plugin itself is developed in the SDK's own repository and published here; a change lands there
and appears on `dev` on the next publish.

## What it does

The SDK replicates state on two planes, and everything else follows from the split.

- **The view plane (CrowdyState).** Fast, client-owned state: movement, animation, transient
  effects. The client that owns an entity writes its state and everyone else sees it. Continuous
  state rides actor updates; a single value is replicated by marking a `UPROPERTY` with
  `meta=(CrowdyState)`.
- **The truth plane (Server Objects).** Server-owned gameplay state: hit points, stats, inventory,
  match rules, held by your app's server code on ck-exec. Clients read it and ask the server to
  change it; the server decides. A Server Object type is a definition asset: the state the server
  keeps, the values players may watch, and the functions they may call, with who may read and call
  them. The editor generates its Rust server code, leaving you one file for the logic, and deploys
  it. The game gets a Server Object by type and Instance Id, follows its watched values and calls
  its functions, from Blueprint nodes, a component, or C++.
- **Entities.** Any actor becomes a networked entity with a `UCrowdyEntityComponent`: a shared
  identity on every client, one owner, and a remote proxy everywhere else.
- **RPC events (`CrowdyEvent`).** Call a function across the network with typed parameters,
  including arrays, sets, maps and object references, aimed at everyone nearby, everyone on a
  channel, or the entity's owner. C++ and Blueprint.
- **Ownership.** An entity has at most one writer, with an explicit ownership-transfer flow; a
  World entity placed in the level has none. Entities Owned By Leader are written by the app's
  Leader, one signed-in client, which exists once the app's server code is deployed. Neither is a
  rule enforcer; rules live in your server code.
- **Replicated subsystems.** A UE subsystem the Leader writes can join the view plane without
  being an actor.
- **Channels, voice, teams, avatars.** Named delivery groups for chat and lobby state; spatial and
  channel voice; teams and roles; per-app avatars and profiles.
- **Authentication.** Sign-in by email and password, magic link or social sign-in, with a
  short-lived, app-scoped gameplay token minted after sign-in.
- **Pluggable rendering.** Remote entities are drawn per map by the shipped actor-pool backend,
  customised through two policy classes or replaced by a backend of your own; the Mass crowd
  backend (the `CrowdyMass` module) is opt-in per map.
- **Crowdy Studio.** An in-editor console to sign in, sync your app configuration, manage teams
  and channels, and reach the web console. Its **Access** page manages features and tier-feature
  grants. Its **Server Compute** page deploys your server code, lists and restores versions,
  switches types off and on, and shows logs and how calls went.

## Requirements

- Unreal Engine 5.8 or 5.9.
- A C++ project (Visual Studio 2022, Desktop C++ workload). Gameplay can be driven entirely from
  Blueprint, but the plugin itself compiles as C++.
- A Crowded Kingdoms account and app. Sign up and reach the team on
  [Discord](https://discord.gg/crowdedkingdoms).

| SDK version | Unreal Engine |
|---|---|
| later than 2.34.0 | 5.9 or newer |
| 2.34.0 | 5.8, 5.9 |
| 2.24.0 to 2.33.0 | 5.8 |

## Installation

1. Download the release you want from the `vX.Y.Z` tags of this repository and unpack it so the
   descriptor sits at `YourProject/Plugins/CrowdySDK/CrowdySDK.uplugin`. Keep it under `Plugins`:
   a plugin reached through an external plugin directory loses the config it ships in `Config/`.
2. Open the project, go to **Edit > Plugins**, find **CrowdySDK**, make sure it is enabled, and
   restart the editor. Regenerate project files if you build from C++.
3. Open **Crowdy Studio** in the editor, sign in, and sync your app. Nothing on the network works
   until your project knows which app it belongs to.

See [Installation](https://docs.crowdedkingdoms.com/unreal-sdk/installation) and
[Crowdy Studio](https://docs.crowdedkingdoms.com/unreal-sdk/studio/overview) for the full setup,
then the [Quickstart](https://docs.crowdedkingdoms.com/unreal-sdk/quickstart) to put your player,
one entity, one event, one replicated property and one server-owned value on screen.

## Module layout

The plugin is split into focused modules under `Source/`:

| Module | Purpose |
|---|---|
| `CrowdySDK` | Foundation interfaces, the game-instance subsystem, and shared utilities. |
| `CrowdyNet` | Networking: the realtime transport, GraphQL client, messaging, and token storage. |
| `CrowdyReplication` | Entity subsystem, RPC event routing, Crowdy State replication, and the rendering backends. |
| `CrowdyExec` | Server Objects: the definition asset, the subsystem, the component, the Blueprint library, and the Leader. |
| `CrowdyExecNodes` | The typed Server Object Blueprint nodes: Get, On Changed and Call, with a pin for every value. |
| `CrowdyExecEditor` | Generate Server Code, the definition asset editor, and the Server Compute page and command line. |
| `CrowdyServices` | Authentication, teams, avatars, and channels. |
| `CrowdyVoice` | Voice capture and playback. |
| `CrowdyMass` | The Mass crowd rendering backend: crowd rows, their animation and events, and spawners. |
| `CrowdyMassNodes` | The Blueprint nodes that call and receive Crowdy events and server values on a Mass crowd entity. |
| `CrowdyModScriptRuntime` | Runs Mod Scripts, sandboxed WebAssembly, on worker threads. Win64 only. |
| `CrowdyCppBridge` | The vendored native client the transport is built on. You never include it directly. |
| `CKSharedTypes` | Shared data structures (entity state, enums). |
| `CrowdyNodes` | The compiler checks for replicated variables. |
| `CrowdySDKEditor` | Editor tooling: registry baking, Blueprint customizations, schema sync. |
| `CrowdyStudio` | The in-editor management console and authoring UI. |

## Documentation

- [SDK guide](https://docs.crowdedkingdoms.com/unreal-sdk/intro), start here
- [Server Logic: Server Objects](https://docs.crowdedkingdoms.com/unreal-sdk/exec/overview)
- [Reference: subsystems, delegates, meta keys, console variables](https://docs.crowdedkingdoms.com/unreal-sdk/reference/subsystems)
- [Changelog](https://docs.crowdedkingdoms.com/releases/intro)

## Support

- Docs: [docs.crowdedkingdoms.com](https://docs.crowdedkingdoms.com/)
- Discord: [discord.gg/crowdedkingdoms](https://discord.gg/crowdedkingdoms)
