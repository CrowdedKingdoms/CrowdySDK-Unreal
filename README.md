# CrowdySDK for Unreal Engine 5

CrowdySDK is a multiplayer networking and state-management plugin for Unreal Engine 5, built for
games with large numbers of concurrent players. It connects your project to the Crowded Kingdoms
platform and gives you a small C++ and Blueprint surface for real-time replication, server-owned
gameplay state, voice, teams, channels, and avatars.

**Current version: 2.31.0** (Unreal Engine 5.8). See the
[changelog](https://docs.crowdedkingdoms.com/releases/intro) and
[What's Changed](https://docs.crowdedkingdoms.com/unreal-sdk/guides/whats-changed) for a project
that integrated an earlier release.

**Upgrading? Read [MIGRATION.md](MIGRATION.md): every release from 2.24.0 lists what changed and the exact steps to migrate.**

**New in 2.31.0:** Get Communication Settings says whether the player ever made each voice and video choice
(Voice Send Chosen and three more), so a game can give a new player its own starting scopes without overwriting a
choice. Nothing breaks.

**New in 2.30.0:** crowd rows built from an actor class cast a shadow when the class's mesh does (turn it off
with Derived Rows Cast Shadows), Crowdy Studio creates channels whose members can speak, any FString marked
CrowdyChannelPicker gets a Pick menu of your app's channels, and voice on a channel can come from where each
speaker stands (Directional Channel Voice, with an optional Channel Attenuation). Nothing breaks; derived rows
now cost some GPU time for their shadows, so read MIGRATION.md.

**New in 2.29.0:** choose the voice microphone (Get Voice Input Devices, Set Voice Input Device), turn
every voice down at once (Set Voice Playback Volume), list the remote entities the actor tracker holds
(Get Tracked Remote Entities), learn when a near tier actor starts or stops standing for an entity (On
Entity Binding Changed, and On Near Tier Binding Changed for the whole world), and keep the signed-in
player's private per-app state (the Get My App State and Set My App State async nodes). Nothing breaks;
follow MIGRATION.md.

**New in 2.28.1:** a patch release. Get Avatar App State answers an avatar with no state for your app
as success with an empty RawState, and Get Avatar App State As gives its output the type's defaults;
a saved state whose size does not match the struct it is read into now fails instead of half-filling it. A
PIE session no longer logs the plugin's own test errors. CrowdyCPP 0.93.0, with no change to the
plugin. Nothing breaks; follow MIGRATION.md.

**New in 2.28.0:** Toggle Owner Echo plays your own voice back again on realtime servers from
v0.48.0, which send it only when asked. Set Voice Speakers and Set Video Speakers have the server
send a player spatial voice or webcam video only from the actor ids named (at most 32, or the app's
own lower cap; nobody for an empty list), and Hear All Voice Speakers and See All Video Speakers go
back to everyone in range; channel voice is not affected, and which players to name is the game's
choice. Speaker lists need realtime server v0.49.0. Studio says plainly when an organization has reached its app
limit. CrowdyCPP 0.92.0 reads the Application API's new address names, so every tier you ship to
needs Application API v2.85.0. Nothing breaks; follow MIGRATION.md.

**New in 2.27.0:** reach is set per map. Map profiles gain Movement Distance (8 chunks), Voice
Distance (1 chunk, was 8), Emote Distance, Snap Distance and Movement Decay, and the Crowdy State
Relevance Distance defaults to 8 chunks (was 4). Other players' copies snap across a teleport
instead of gliding. A Crowdy Voice settings page adds flat or spatial playback, with a shipped
attenuation you can replace; the nearest speakers are heard instead of the first 16; and each
player's voice can be muted or turned down by user id. Channel voice lets you hear a channel's
members wherever they are and, in Talk mode, be heard by them (Listen mode sends nothing), with a
new Send Voice permission and Create Channel's Members Can Speak (off by default). CrowdyCPP 0.88.0. Blueprint needs nothing but a new Limit Reached pin to wire; in C++,
`FillEmoteRequest`, `FCrowdyVoiceSettings::ApplyTo` and `CreateChannel` take one more argument and
`FCrowdyVoiceSettings::DistanceChunks` is a `TOptional`. Follow MIGRATION.md.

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
- **Authentication.** Passwordless sign-in (email and password, magic link, social sign-in) with
  a short-lived, app-scoped gameplay token minted after sign-in.
- **Pluggable rendering.** Remote entities are drawn per map by the shipped actor-pool backend,
  customised through two policy classes or replaced by a backend of your own; a Mass Entity
  backend exists as a separate, opt-in plugin.
- **Crowdy Studio.** An in-editor console to sign in, sync your app configuration, manage teams
  and channels, and reach the web console. Its **Access** page manages features and tier-feature
  grants. Its **Server Compute** page deploys your server code, lists and restores versions,
  switches types off and on, and shows logs and how calls went.

## Requirements

- Unreal Engine 5.8.
- A C++ project (Visual Studio 2022, Desktop C++ workload). Gameplay can be driven entirely from
  Blueprint, but the plugin itself compiles as C++.
- A Crowded Kingdoms account and app. Sign up and reach the team on
  [Discord](https://discord.gg/crowdedkingdoms).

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
- [Server Logic: Server Objects](https://docs.dev.crowdedkingdoms.com/unreal-sdk/exec/overview) (dev docs until the next release)
- [Reference: subsystems, delegates, meta keys, console variables](https://docs.crowdedkingdoms.com/unreal-sdk/reference/subsystems)
- [Changelog](https://docs.crowdedkingdoms.com/releases/intro)

## Support

- Docs: [docs.crowdedkingdoms.com](https://docs.crowdedkingdoms.com/)
- Discord: [discord.gg/crowdedkingdoms](https://discord.gg/crowdedkingdoms)
