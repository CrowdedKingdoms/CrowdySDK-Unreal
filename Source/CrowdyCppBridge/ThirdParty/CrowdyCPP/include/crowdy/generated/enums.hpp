// GENERATED FILE — do not edit by hand.
// Regenerate with: node scripts/codegen.mjs
// Inputs: operations/**/*.graphql and schema.gql (synced from the published
// SDL at https://docs.crowdedkingdoms.com/schema/application-api.graphql).
// schema.gql sha256: 53c9bf577370fc3d313926c8b4cd10eefac61cb60d5a1f7e3370a26d855f520a
// operations sha256: f325ee990404d033b2817787e7d466fa06d8bc825c49a8e26e5f261bfb246cfd

#pragma once

#include <optional>
#include <string_view>

/// GraphQL enums from the published schema. Values keep their wire spelling;
/// toString/fromString convert between the enum and the GraphQL string.
namespace crowdy::gen {

enum class AllowancePeriod {
  HOUR,
  DAY,
  MONTH,
};

inline constexpr std::string_view toString(AllowancePeriod v) {
  switch (v) {
    case AllowancePeriod::HOUR: return "HOUR";
    case AllowancePeriod::DAY: return "DAY";
    case AllowancePeriod::MONTH: return "MONTH";
  }
  return "";
}

inline std::optional<AllowancePeriod> allowancePeriodFromString(std::string_view s) {
  if (s == "HOUR") return AllowancePeriod::HOUR;
  if (s == "DAY") return AllowancePeriod::DAY;
  if (s == "MONTH") return AllowancePeriod::MONTH;
  return std::nullopt;
}

enum class AppDeploymentTarget {
  NONE,
  SHARED,
  DEDICATED,
};

inline constexpr std::string_view toString(AppDeploymentTarget v) {
  switch (v) {
    case AppDeploymentTarget::NONE: return "NONE";
    case AppDeploymentTarget::SHARED: return "SHARED";
    case AppDeploymentTarget::DEDICATED: return "DEDICATED";
  }
  return "";
}

inline std::optional<AppDeploymentTarget> appDeploymentTargetFromString(std::string_view s) {
  if (s == "NONE") return AppDeploymentTarget::NONE;
  if (s == "SHARED") return AppDeploymentTarget::SHARED;
  if (s == "DEDICATED") return AppDeploymentTarget::DEDICATED;
  return std::nullopt;
}

enum class AppRuntimeStatus {
  ACTIVE,
  GRACE,
  DENIED,
  SUSPENDED,
};

inline constexpr std::string_view toString(AppRuntimeStatus v) {
  switch (v) {
    case AppRuntimeStatus::ACTIVE: return "ACTIVE";
    case AppRuntimeStatus::GRACE: return "GRACE";
    case AppRuntimeStatus::DENIED: return "DENIED";
    case AppRuntimeStatus::SUSPENDED: return "SUSPENDED";
  }
  return "";
}

inline std::optional<AppRuntimeStatus> appRuntimeStatusFromString(std::string_view s) {
  if (s == "ACTIVE") return AppRuntimeStatus::ACTIVE;
  if (s == "GRACE") return AppRuntimeStatus::GRACE;
  if (s == "DENIED") return AppRuntimeStatus::DENIED;
  if (s == "SUSPENDED") return AppRuntimeStatus::SUSPENDED;
  return std::nullopt;
}

enum class AppStatus {
  DRAFT,
  LIVE,
  ARCHIVED,
};

inline constexpr std::string_view toString(AppStatus v) {
  switch (v) {
    case AppStatus::DRAFT: return "DRAFT";
    case AppStatus::LIVE: return "LIVE";
    case AppStatus::ARCHIVED: return "ARCHIVED";
  }
  return "";
}

inline std::optional<AppStatus> appStatusFromString(std::string_view s) {
  if (s == "DRAFT") return AppStatus::DRAFT;
  if (s == "LIVE") return AppStatus::LIVE;
  if (s == "ARCHIVED") return AppStatus::ARCHIVED;
  return std::nullopt;
}

enum class AppVisibility {
  PUBLIC,
  UNLISTED,
  PRIVATE,
};

inline constexpr std::string_view toString(AppVisibility v) {
  switch (v) {
    case AppVisibility::PUBLIC: return "PUBLIC";
    case AppVisibility::UNLISTED: return "UNLISTED";
    case AppVisibility::PRIVATE: return "PRIVATE";
  }
  return "";
}

inline std::optional<AppVisibility> appVisibilityFromString(std::string_view s) {
  if (s == "PUBLIC") return AppVisibility::PUBLIC;
  if (s == "UNLISTED") return AppVisibility::UNLISTED;
  if (s == "PRIVATE") return AppVisibility::PRIVATE;
  return std::nullopt;
}

enum class CheckoutPurpose {
  ORG_WALLET_TOPUP,
  PLAYER_WALLET_TOPUP,
  APP_ACCESS_PURCHASE,
};

inline constexpr std::string_view toString(CheckoutPurpose v) {
  switch (v) {
    case CheckoutPurpose::ORG_WALLET_TOPUP: return "ORG_WALLET_TOPUP";
    case CheckoutPurpose::PLAYER_WALLET_TOPUP: return "PLAYER_WALLET_TOPUP";
    case CheckoutPurpose::APP_ACCESS_PURCHASE: return "APP_ACCESS_PURCHASE";
  }
  return "";
}

inline std::optional<CheckoutPurpose> checkoutPurposeFromString(std::string_view s) {
  if (s == "ORG_WALLET_TOPUP") return CheckoutPurpose::ORG_WALLET_TOPUP;
  if (s == "PLAYER_WALLET_TOPUP") return CheckoutPurpose::PLAYER_WALLET_TOPUP;
  if (s == "APP_ACCESS_PURCHASE") return CheckoutPurpose::APP_ACCESS_PURCHASE;
  return std::nullopt;
}

enum class CheckoutStatus {
  PENDING,
  COMPLETED,
  FAILED,
  EXPIRED,
  CANCELED,
};

inline constexpr std::string_view toString(CheckoutStatus v) {
  switch (v) {
    case CheckoutStatus::PENDING: return "PENDING";
    case CheckoutStatus::COMPLETED: return "COMPLETED";
    case CheckoutStatus::FAILED: return "FAILED";
    case CheckoutStatus::EXPIRED: return "EXPIRED";
    case CheckoutStatus::CANCELED: return "CANCELED";
  }
  return "";
}

inline std::optional<CheckoutStatus> checkoutStatusFromString(std::string_view s) {
  if (s == "PENDING") return CheckoutStatus::PENDING;
  if (s == "COMPLETED") return CheckoutStatus::COMPLETED;
  if (s == "FAILED") return CheckoutStatus::FAILED;
  if (s == "EXPIRED") return CheckoutStatus::EXPIRED;
  if (s == "CANCELED") return CheckoutStatus::CANCELED;
  return std::nullopt;
}

enum class CodeAdmissionMode {
  IMPLICIT_ALLOW,
  ALLOW_LIST,
};

inline constexpr std::string_view toString(CodeAdmissionMode v) {
  switch (v) {
    case CodeAdmissionMode::IMPLICIT_ALLOW: return "IMPLICIT_ALLOW";
    case CodeAdmissionMode::ALLOW_LIST: return "ALLOW_LIST";
  }
  return "";
}

inline std::optional<CodeAdmissionMode> codeAdmissionModeFromString(std::string_view s) {
  if (s == "IMPLICIT_ALLOW") return CodeAdmissionMode::IMPLICIT_ALLOW;
  if (s == "ALLOW_LIST") return CodeAdmissionMode::ALLOW_LIST;
  return std::nullopt;
}

enum class CodeAdmissionSubjectKind {
  CODE,
  AUTHOR,
  ORG,
};

inline constexpr std::string_view toString(CodeAdmissionSubjectKind v) {
  switch (v) {
    case CodeAdmissionSubjectKind::CODE: return "CODE";
    case CodeAdmissionSubjectKind::AUTHOR: return "AUTHOR";
    case CodeAdmissionSubjectKind::ORG: return "ORG";
  }
  return "";
}

inline std::optional<CodeAdmissionSubjectKind> codeAdmissionSubjectKindFromString(std::string_view s) {
  if (s == "CODE") return CodeAdmissionSubjectKind::CODE;
  if (s == "AUTHOR") return CodeAdmissionSubjectKind::AUTHOR;
  if (s == "ORG") return CodeAdmissionSubjectKind::ORG;
  return std::nullopt;
}

enum class CommScope {
  OFF,
  CONTACTS,
  EVERYONE,
};

inline constexpr std::string_view toString(CommScope v) {
  switch (v) {
    case CommScope::OFF: return "OFF";
    case CommScope::CONTACTS: return "CONTACTS";
    case CommScope::EVERYONE: return "EVERYONE";
  }
  return "";
}

inline std::optional<CommScope> commScopeFromString(std::string_view s) {
  if (s == "OFF") return CommScope::OFF;
  if (s == "CONTACTS") return CommScope::CONTACTS;
  if (s == "EVERYONE") return CommScope::EVERYONE;
  return std::nullopt;
}

enum class ContactRequestDirection {
  INCOMING,
  OUTGOING,
};

inline constexpr std::string_view toString(ContactRequestDirection v) {
  switch (v) {
    case ContactRequestDirection::INCOMING: return "INCOMING";
    case ContactRequestDirection::OUTGOING: return "OUTGOING";
  }
  return "";
}

inline std::optional<ContactRequestDirection> contactRequestDirectionFromString(std::string_view s) {
  if (s == "INCOMING") return ContactRequestDirection::INCOMING;
  if (s == "OUTGOING") return ContactRequestDirection::OUTGOING;
  return std::nullopt;
}

enum class ContactState {
  PENDING,
  ACCEPTED,
};

inline constexpr std::string_view toString(ContactState v) {
  switch (v) {
    case ContactState::PENDING: return "PENDING";
    case ContactState::ACCEPTED: return "ACCEPTED";
  }
  return "";
}

inline std::optional<ContactState> contactStateFromString(std::string_view s) {
  if (s == "PENDING") return ContactState::PENDING;
  if (s == "ACCEPTED") return ContactState::ACCEPTED;
  return std::nullopt;
}

enum class CrmSyncMode {
  OFF,
  SHADOW,
  LIVE,
};

inline constexpr std::string_view toString(CrmSyncMode v) {
  switch (v) {
    case CrmSyncMode::OFF: return "OFF";
    case CrmSyncMode::SHADOW: return "SHADOW";
    case CrmSyncMode::LIVE: return "LIVE";
  }
  return "";
}

inline std::optional<CrmSyncMode> crmSyncModeFromString(std::string_view s) {
  if (s == "OFF") return CrmSyncMode::OFF;
  if (s == "SHADOW") return CrmSyncMode::SHADOW;
  if (s == "LIVE") return CrmSyncMode::LIVE;
  return std::nullopt;
}

enum class CrowdyStudioAgentApprovalStatus {
  PENDING,
  GRANTED,
  DENIED,
  CONSUMED,
  REVOKED,
  EXPIRED,
};

inline constexpr std::string_view toString(CrowdyStudioAgentApprovalStatus v) {
  switch (v) {
    case CrowdyStudioAgentApprovalStatus::PENDING: return "PENDING";
    case CrowdyStudioAgentApprovalStatus::GRANTED: return "GRANTED";
    case CrowdyStudioAgentApprovalStatus::DENIED: return "DENIED";
    case CrowdyStudioAgentApprovalStatus::CONSUMED: return "CONSUMED";
    case CrowdyStudioAgentApprovalStatus::REVOKED: return "REVOKED";
    case CrowdyStudioAgentApprovalStatus::EXPIRED: return "EXPIRED";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentApprovalStatus> crowdyStudioAgentApprovalStatusFromString(std::string_view s) {
  if (s == "PENDING") return CrowdyStudioAgentApprovalStatus::PENDING;
  if (s == "GRANTED") return CrowdyStudioAgentApprovalStatus::GRANTED;
  if (s == "DENIED") return CrowdyStudioAgentApprovalStatus::DENIED;
  if (s == "CONSUMED") return CrowdyStudioAgentApprovalStatus::CONSUMED;
  if (s == "REVOKED") return CrowdyStudioAgentApprovalStatus::REVOKED;
  if (s == "EXPIRED") return CrowdyStudioAgentApprovalStatus::EXPIRED;
  return std::nullopt;
}

enum class CrowdyStudioAgentEventType {
  SESSION_CREATED,
  SESSION_PAUSED,
  SESSION_RESUMED,
  SESSION_CLOSED,
  CLIENT_ATTACHED,
  CLIENT_DETACHED,
  MODE_SELECTED,
  USER_MESSAGE,
  RUN_STARTED,
  ASSISTANT_CHUNK,
  ASSISTANT_MESSAGE,
  TOOL_PROPOSED,
  TOOL_DISPATCHED,
  TOOL_SUCCEEDED,
  TOOL_FAILED,
  TOOL_DENIED,
  TOOL_TIMED_OUT,
  TOOL_OUTCOME_UNKNOWN,
  APPROVAL_REQUESTED,
  APPROVAL_GRANTED,
  APPROVAL_DENIED,
  APPROVAL_CONSUMED,
  APPROVAL_EXPIRED,
  CHECKPOINT_CREATED,
  CHECKPOINT_RESTORED,
  LEASE_GRANTED,
  LEASE_REVOKED,
  LEASE_EXPIRED,
  CONTEXT_CHANGED,
  BUDGET_UPDATED,
  RUN_PAUSED,
  RUN_SUCCEEDED,
  RUN_FAILED,
  RUN_CANCELLED,
  RUN_PREEMPTED,
};

inline constexpr std::string_view toString(CrowdyStudioAgentEventType v) {
  switch (v) {
    case CrowdyStudioAgentEventType::SESSION_CREATED: return "SESSION_CREATED";
    case CrowdyStudioAgentEventType::SESSION_PAUSED: return "SESSION_PAUSED";
    case CrowdyStudioAgentEventType::SESSION_RESUMED: return "SESSION_RESUMED";
    case CrowdyStudioAgentEventType::SESSION_CLOSED: return "SESSION_CLOSED";
    case CrowdyStudioAgentEventType::CLIENT_ATTACHED: return "CLIENT_ATTACHED";
    case CrowdyStudioAgentEventType::CLIENT_DETACHED: return "CLIENT_DETACHED";
    case CrowdyStudioAgentEventType::MODE_SELECTED: return "MODE_SELECTED";
    case CrowdyStudioAgentEventType::USER_MESSAGE: return "USER_MESSAGE";
    case CrowdyStudioAgentEventType::RUN_STARTED: return "RUN_STARTED";
    case CrowdyStudioAgentEventType::ASSISTANT_CHUNK: return "ASSISTANT_CHUNK";
    case CrowdyStudioAgentEventType::ASSISTANT_MESSAGE: return "ASSISTANT_MESSAGE";
    case CrowdyStudioAgentEventType::TOOL_PROPOSED: return "TOOL_PROPOSED";
    case CrowdyStudioAgentEventType::TOOL_DISPATCHED: return "TOOL_DISPATCHED";
    case CrowdyStudioAgentEventType::TOOL_SUCCEEDED: return "TOOL_SUCCEEDED";
    case CrowdyStudioAgentEventType::TOOL_FAILED: return "TOOL_FAILED";
    case CrowdyStudioAgentEventType::TOOL_DENIED: return "TOOL_DENIED";
    case CrowdyStudioAgentEventType::TOOL_TIMED_OUT: return "TOOL_TIMED_OUT";
    case CrowdyStudioAgentEventType::TOOL_OUTCOME_UNKNOWN: return "TOOL_OUTCOME_UNKNOWN";
    case CrowdyStudioAgentEventType::APPROVAL_REQUESTED: return "APPROVAL_REQUESTED";
    case CrowdyStudioAgentEventType::APPROVAL_GRANTED: return "APPROVAL_GRANTED";
    case CrowdyStudioAgentEventType::APPROVAL_DENIED: return "APPROVAL_DENIED";
    case CrowdyStudioAgentEventType::APPROVAL_CONSUMED: return "APPROVAL_CONSUMED";
    case CrowdyStudioAgentEventType::APPROVAL_EXPIRED: return "APPROVAL_EXPIRED";
    case CrowdyStudioAgentEventType::CHECKPOINT_CREATED: return "CHECKPOINT_CREATED";
    case CrowdyStudioAgentEventType::CHECKPOINT_RESTORED: return "CHECKPOINT_RESTORED";
    case CrowdyStudioAgentEventType::LEASE_GRANTED: return "LEASE_GRANTED";
    case CrowdyStudioAgentEventType::LEASE_REVOKED: return "LEASE_REVOKED";
    case CrowdyStudioAgentEventType::LEASE_EXPIRED: return "LEASE_EXPIRED";
    case CrowdyStudioAgentEventType::CONTEXT_CHANGED: return "CONTEXT_CHANGED";
    case CrowdyStudioAgentEventType::BUDGET_UPDATED: return "BUDGET_UPDATED";
    case CrowdyStudioAgentEventType::RUN_PAUSED: return "RUN_PAUSED";
    case CrowdyStudioAgentEventType::RUN_SUCCEEDED: return "RUN_SUCCEEDED";
    case CrowdyStudioAgentEventType::RUN_FAILED: return "RUN_FAILED";
    case CrowdyStudioAgentEventType::RUN_CANCELLED: return "RUN_CANCELLED";
    case CrowdyStudioAgentEventType::RUN_PREEMPTED: return "RUN_PREEMPTED";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentEventType> crowdyStudioAgentEventTypeFromString(std::string_view s) {
  if (s == "SESSION_CREATED") return CrowdyStudioAgentEventType::SESSION_CREATED;
  if (s == "SESSION_PAUSED") return CrowdyStudioAgentEventType::SESSION_PAUSED;
  if (s == "SESSION_RESUMED") return CrowdyStudioAgentEventType::SESSION_RESUMED;
  if (s == "SESSION_CLOSED") return CrowdyStudioAgentEventType::SESSION_CLOSED;
  if (s == "CLIENT_ATTACHED") return CrowdyStudioAgentEventType::CLIENT_ATTACHED;
  if (s == "CLIENT_DETACHED") return CrowdyStudioAgentEventType::CLIENT_DETACHED;
  if (s == "MODE_SELECTED") return CrowdyStudioAgentEventType::MODE_SELECTED;
  if (s == "USER_MESSAGE") return CrowdyStudioAgentEventType::USER_MESSAGE;
  if (s == "RUN_STARTED") return CrowdyStudioAgentEventType::RUN_STARTED;
  if (s == "ASSISTANT_CHUNK") return CrowdyStudioAgentEventType::ASSISTANT_CHUNK;
  if (s == "ASSISTANT_MESSAGE") return CrowdyStudioAgentEventType::ASSISTANT_MESSAGE;
  if (s == "TOOL_PROPOSED") return CrowdyStudioAgentEventType::TOOL_PROPOSED;
  if (s == "TOOL_DISPATCHED") return CrowdyStudioAgentEventType::TOOL_DISPATCHED;
  if (s == "TOOL_SUCCEEDED") return CrowdyStudioAgentEventType::TOOL_SUCCEEDED;
  if (s == "TOOL_FAILED") return CrowdyStudioAgentEventType::TOOL_FAILED;
  if (s == "TOOL_DENIED") return CrowdyStudioAgentEventType::TOOL_DENIED;
  if (s == "TOOL_TIMED_OUT") return CrowdyStudioAgentEventType::TOOL_TIMED_OUT;
  if (s == "TOOL_OUTCOME_UNKNOWN") return CrowdyStudioAgentEventType::TOOL_OUTCOME_UNKNOWN;
  if (s == "APPROVAL_REQUESTED") return CrowdyStudioAgentEventType::APPROVAL_REQUESTED;
  if (s == "APPROVAL_GRANTED") return CrowdyStudioAgentEventType::APPROVAL_GRANTED;
  if (s == "APPROVAL_DENIED") return CrowdyStudioAgentEventType::APPROVAL_DENIED;
  if (s == "APPROVAL_CONSUMED") return CrowdyStudioAgentEventType::APPROVAL_CONSUMED;
  if (s == "APPROVAL_EXPIRED") return CrowdyStudioAgentEventType::APPROVAL_EXPIRED;
  if (s == "CHECKPOINT_CREATED") return CrowdyStudioAgentEventType::CHECKPOINT_CREATED;
  if (s == "CHECKPOINT_RESTORED") return CrowdyStudioAgentEventType::CHECKPOINT_RESTORED;
  if (s == "LEASE_GRANTED") return CrowdyStudioAgentEventType::LEASE_GRANTED;
  if (s == "LEASE_REVOKED") return CrowdyStudioAgentEventType::LEASE_REVOKED;
  if (s == "LEASE_EXPIRED") return CrowdyStudioAgentEventType::LEASE_EXPIRED;
  if (s == "CONTEXT_CHANGED") return CrowdyStudioAgentEventType::CONTEXT_CHANGED;
  if (s == "BUDGET_UPDATED") return CrowdyStudioAgentEventType::BUDGET_UPDATED;
  if (s == "RUN_PAUSED") return CrowdyStudioAgentEventType::RUN_PAUSED;
  if (s == "RUN_SUCCEEDED") return CrowdyStudioAgentEventType::RUN_SUCCEEDED;
  if (s == "RUN_FAILED") return CrowdyStudioAgentEventType::RUN_FAILED;
  if (s == "RUN_CANCELLED") return CrowdyStudioAgentEventType::RUN_CANCELLED;
  if (s == "RUN_PREEMPTED") return CrowdyStudioAgentEventType::RUN_PREEMPTED;
  return std::nullopt;
}

enum class CrowdyStudioAgentLeaseStatus {
  ACTIVE,
  REVOKED,
  EXPIRED,
};

inline constexpr std::string_view toString(CrowdyStudioAgentLeaseStatus v) {
  switch (v) {
    case CrowdyStudioAgentLeaseStatus::ACTIVE: return "ACTIVE";
    case CrowdyStudioAgentLeaseStatus::REVOKED: return "REVOKED";
    case CrowdyStudioAgentLeaseStatus::EXPIRED: return "EXPIRED";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentLeaseStatus> crowdyStudioAgentLeaseStatusFromString(std::string_view s) {
  if (s == "ACTIVE") return CrowdyStudioAgentLeaseStatus::ACTIVE;
  if (s == "REVOKED") return CrowdyStudioAgentLeaseStatus::REVOKED;
  if (s == "EXPIRED") return CrowdyStudioAgentLeaseStatus::EXPIRED;
  return std::nullopt;
}

enum class CrowdyStudioAgentLeaseType {
  WORKSPACE,
  PLAY,
};

inline constexpr std::string_view toString(CrowdyStudioAgentLeaseType v) {
  switch (v) {
    case CrowdyStudioAgentLeaseType::WORKSPACE: return "WORKSPACE";
    case CrowdyStudioAgentLeaseType::PLAY: return "PLAY";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentLeaseType> crowdyStudioAgentLeaseTypeFromString(std::string_view s) {
  if (s == "WORKSPACE") return CrowdyStudioAgentLeaseType::WORKSPACE;
  if (s == "PLAY") return CrowdyStudioAgentLeaseType::PLAY;
  return std::nullopt;
}

enum class CrowdyStudioAgentMode {
  ASK,
  BUILD,
  PLAY,
};

inline constexpr std::string_view toString(CrowdyStudioAgentMode v) {
  switch (v) {
    case CrowdyStudioAgentMode::ASK: return "ASK";
    case CrowdyStudioAgentMode::BUILD: return "BUILD";
    case CrowdyStudioAgentMode::PLAY: return "PLAY";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentMode> crowdyStudioAgentModeFromString(std::string_view s) {
  if (s == "ASK") return CrowdyStudioAgentMode::ASK;
  if (s == "BUILD") return CrowdyStudioAgentMode::BUILD;
  if (s == "PLAY") return CrowdyStudioAgentMode::PLAY;
  return std::nullopt;
}

enum class CrowdyStudioAgentPolicyKind {
  PLATFORM,
  APP,
  EFFECTIVE,
};

inline constexpr std::string_view toString(CrowdyStudioAgentPolicyKind v) {
  switch (v) {
    case CrowdyStudioAgentPolicyKind::PLATFORM: return "PLATFORM";
    case CrowdyStudioAgentPolicyKind::APP: return "APP";
    case CrowdyStudioAgentPolicyKind::EFFECTIVE: return "EFFECTIVE";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentPolicyKind> crowdyStudioAgentPolicyKindFromString(std::string_view s) {
  if (s == "PLATFORM") return CrowdyStudioAgentPolicyKind::PLATFORM;
  if (s == "APP") return CrowdyStudioAgentPolicyKind::APP;
  if (s == "EFFECTIVE") return CrowdyStudioAgentPolicyKind::EFFECTIVE;
  return std::nullopt;
}

enum class CrowdyStudioAgentRiskClass {
  READ_ONLY,
  ROUTINE_WRITE,
  WORLD_CONTROL,
  DESTRUCTIVE,
  TRUST_CONSENT,
  ECONOMIC,
  IRREVERSIBLE,
};

inline constexpr std::string_view toString(CrowdyStudioAgentRiskClass v) {
  switch (v) {
    case CrowdyStudioAgentRiskClass::READ_ONLY: return "READ_ONLY";
    case CrowdyStudioAgentRiskClass::ROUTINE_WRITE: return "ROUTINE_WRITE";
    case CrowdyStudioAgentRiskClass::WORLD_CONTROL: return "WORLD_CONTROL";
    case CrowdyStudioAgentRiskClass::DESTRUCTIVE: return "DESTRUCTIVE";
    case CrowdyStudioAgentRiskClass::TRUST_CONSENT: return "TRUST_CONSENT";
    case CrowdyStudioAgentRiskClass::ECONOMIC: return "ECONOMIC";
    case CrowdyStudioAgentRiskClass::IRREVERSIBLE: return "IRREVERSIBLE";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentRiskClass> crowdyStudioAgentRiskClassFromString(std::string_view s) {
  if (s == "READ_ONLY") return CrowdyStudioAgentRiskClass::READ_ONLY;
  if (s == "ROUTINE_WRITE") return CrowdyStudioAgentRiskClass::ROUTINE_WRITE;
  if (s == "WORLD_CONTROL") return CrowdyStudioAgentRiskClass::WORLD_CONTROL;
  if (s == "DESTRUCTIVE") return CrowdyStudioAgentRiskClass::DESTRUCTIVE;
  if (s == "TRUST_CONSENT") return CrowdyStudioAgentRiskClass::TRUST_CONSENT;
  if (s == "ECONOMIC") return CrowdyStudioAgentRiskClass::ECONOMIC;
  if (s == "IRREVERSIBLE") return CrowdyStudioAgentRiskClass::IRREVERSIBLE;
  return std::nullopt;
}

enum class CrowdyStudioAgentRunStatus {
  QUEUED,
  RUNNING,
  WAITING_FOR_TOOL,
  WAITING_FOR_APPROVAL,
  PAUSED,
  SUCCEEDED,
  FAILED,
  CANCELLED,
  PREEMPTED,
};

inline constexpr std::string_view toString(CrowdyStudioAgentRunStatus v) {
  switch (v) {
    case CrowdyStudioAgentRunStatus::QUEUED: return "QUEUED";
    case CrowdyStudioAgentRunStatus::RUNNING: return "RUNNING";
    case CrowdyStudioAgentRunStatus::WAITING_FOR_TOOL: return "WAITING_FOR_TOOL";
    case CrowdyStudioAgentRunStatus::WAITING_FOR_APPROVAL: return "WAITING_FOR_APPROVAL";
    case CrowdyStudioAgentRunStatus::PAUSED: return "PAUSED";
    case CrowdyStudioAgentRunStatus::SUCCEEDED: return "SUCCEEDED";
    case CrowdyStudioAgentRunStatus::FAILED: return "FAILED";
    case CrowdyStudioAgentRunStatus::CANCELLED: return "CANCELLED";
    case CrowdyStudioAgentRunStatus::PREEMPTED: return "PREEMPTED";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentRunStatus> crowdyStudioAgentRunStatusFromString(std::string_view s) {
  if (s == "QUEUED") return CrowdyStudioAgentRunStatus::QUEUED;
  if (s == "RUNNING") return CrowdyStudioAgentRunStatus::RUNNING;
  if (s == "WAITING_FOR_TOOL") return CrowdyStudioAgentRunStatus::WAITING_FOR_TOOL;
  if (s == "WAITING_FOR_APPROVAL") return CrowdyStudioAgentRunStatus::WAITING_FOR_APPROVAL;
  if (s == "PAUSED") return CrowdyStudioAgentRunStatus::PAUSED;
  if (s == "SUCCEEDED") return CrowdyStudioAgentRunStatus::SUCCEEDED;
  if (s == "FAILED") return CrowdyStudioAgentRunStatus::FAILED;
  if (s == "CANCELLED") return CrowdyStudioAgentRunStatus::CANCELLED;
  if (s == "PREEMPTED") return CrowdyStudioAgentRunStatus::PREEMPTED;
  return std::nullopt;
}

enum class CrowdyStudioAgentSessionStatus {
  ACTIVE,
  PAUSED,
  CLOSED,
  REVOKED,
};

inline constexpr std::string_view toString(CrowdyStudioAgentSessionStatus v) {
  switch (v) {
    case CrowdyStudioAgentSessionStatus::ACTIVE: return "ACTIVE";
    case CrowdyStudioAgentSessionStatus::PAUSED: return "PAUSED";
    case CrowdyStudioAgentSessionStatus::CLOSED: return "CLOSED";
    case CrowdyStudioAgentSessionStatus::REVOKED: return "REVOKED";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentSessionStatus> crowdyStudioAgentSessionStatusFromString(std::string_view s) {
  if (s == "ACTIVE") return CrowdyStudioAgentSessionStatus::ACTIVE;
  if (s == "PAUSED") return CrowdyStudioAgentSessionStatus::PAUSED;
  if (s == "CLOSED") return CrowdyStudioAgentSessionStatus::CLOSED;
  if (s == "REVOKED") return CrowdyStudioAgentSessionStatus::REVOKED;
  return std::nullopt;
}

enum class CrowdyStudioAgentToolCallStatus {
  PROPOSED,
  WAITING_FOR_APPROVAL,
  DISPATCHED,
  RUNNING,
  SUCCEEDED,
  FAILED,
  DENIED,
  TIMED_OUT,
  CANCELLED,
  STALE,
  OUTCOME_UNKNOWN,
};

inline constexpr std::string_view toString(CrowdyStudioAgentToolCallStatus v) {
  switch (v) {
    case CrowdyStudioAgentToolCallStatus::PROPOSED: return "PROPOSED";
    case CrowdyStudioAgentToolCallStatus::WAITING_FOR_APPROVAL: return "WAITING_FOR_APPROVAL";
    case CrowdyStudioAgentToolCallStatus::DISPATCHED: return "DISPATCHED";
    case CrowdyStudioAgentToolCallStatus::RUNNING: return "RUNNING";
    case CrowdyStudioAgentToolCallStatus::SUCCEEDED: return "SUCCEEDED";
    case CrowdyStudioAgentToolCallStatus::FAILED: return "FAILED";
    case CrowdyStudioAgentToolCallStatus::DENIED: return "DENIED";
    case CrowdyStudioAgentToolCallStatus::TIMED_OUT: return "TIMED_OUT";
    case CrowdyStudioAgentToolCallStatus::CANCELLED: return "CANCELLED";
    case CrowdyStudioAgentToolCallStatus::STALE: return "STALE";
    case CrowdyStudioAgentToolCallStatus::OUTCOME_UNKNOWN: return "OUTCOME_UNKNOWN";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentToolCallStatus> crowdyStudioAgentToolCallStatusFromString(std::string_view s) {
  if (s == "PROPOSED") return CrowdyStudioAgentToolCallStatus::PROPOSED;
  if (s == "WAITING_FOR_APPROVAL") return CrowdyStudioAgentToolCallStatus::WAITING_FOR_APPROVAL;
  if (s == "DISPATCHED") return CrowdyStudioAgentToolCallStatus::DISPATCHED;
  if (s == "RUNNING") return CrowdyStudioAgentToolCallStatus::RUNNING;
  if (s == "SUCCEEDED") return CrowdyStudioAgentToolCallStatus::SUCCEEDED;
  if (s == "FAILED") return CrowdyStudioAgentToolCallStatus::FAILED;
  if (s == "DENIED") return CrowdyStudioAgentToolCallStatus::DENIED;
  if (s == "TIMED_OUT") return CrowdyStudioAgentToolCallStatus::TIMED_OUT;
  if (s == "CANCELLED") return CrowdyStudioAgentToolCallStatus::CANCELLED;
  if (s == "STALE") return CrowdyStudioAgentToolCallStatus::STALE;
  if (s == "OUTCOME_UNKNOWN") return CrowdyStudioAgentToolCallStatus::OUTCOME_UNKNOWN;
  return std::nullopt;
}

enum class CrowdyStudioAgentToolExecutor {
  SERVER,
  BROWSER,
};

inline constexpr std::string_view toString(CrowdyStudioAgentToolExecutor v) {
  switch (v) {
    case CrowdyStudioAgentToolExecutor::SERVER: return "SERVER";
    case CrowdyStudioAgentToolExecutor::BROWSER: return "BROWSER";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentToolExecutor> crowdyStudioAgentToolExecutorFromString(std::string_view s) {
  if (s == "SERVER") return CrowdyStudioAgentToolExecutor::SERVER;
  if (s == "BROWSER") return CrowdyStudioAgentToolExecutor::BROWSER;
  return std::nullopt;
}

enum class CrowdyStudioAgentToolResultStatus {
  SUCCEEDED,
  FAILED,
  CANCELLED,
  TIMED_OUT,
  OUTCOME_UNKNOWN,
};

inline constexpr std::string_view toString(CrowdyStudioAgentToolResultStatus v) {
  switch (v) {
    case CrowdyStudioAgentToolResultStatus::SUCCEEDED: return "SUCCEEDED";
    case CrowdyStudioAgentToolResultStatus::FAILED: return "FAILED";
    case CrowdyStudioAgentToolResultStatus::CANCELLED: return "CANCELLED";
    case CrowdyStudioAgentToolResultStatus::TIMED_OUT: return "TIMED_OUT";
    case CrowdyStudioAgentToolResultStatus::OUTCOME_UNKNOWN: return "OUTCOME_UNKNOWN";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentToolResultStatus> crowdyStudioAgentToolResultStatusFromString(std::string_view s) {
  if (s == "SUCCEEDED") return CrowdyStudioAgentToolResultStatus::SUCCEEDED;
  if (s == "FAILED") return CrowdyStudioAgentToolResultStatus::FAILED;
  if (s == "CANCELLED") return CrowdyStudioAgentToolResultStatus::CANCELLED;
  if (s == "TIMED_OUT") return CrowdyStudioAgentToolResultStatus::TIMED_OUT;
  if (s == "OUTCOME_UNKNOWN") return CrowdyStudioAgentToolResultStatus::OUTCOME_UNKNOWN;
  return std::nullopt;
}

enum class CrowdyStudioAgentToolRisk {
  READ_ONLY,
  ROUTINE_WRITE,
  WORLD_CONTROL,
  DESTRUCTIVE,
  TRUST_CONSENT,
  ECONOMIC,
  IRREVERSIBLE,
};

inline constexpr std::string_view toString(CrowdyStudioAgentToolRisk v) {
  switch (v) {
    case CrowdyStudioAgentToolRisk::READ_ONLY: return "READ_ONLY";
    case CrowdyStudioAgentToolRisk::ROUTINE_WRITE: return "ROUTINE_WRITE";
    case CrowdyStudioAgentToolRisk::WORLD_CONTROL: return "WORLD_CONTROL";
    case CrowdyStudioAgentToolRisk::DESTRUCTIVE: return "DESTRUCTIVE";
    case CrowdyStudioAgentToolRisk::TRUST_CONSENT: return "TRUST_CONSENT";
    case CrowdyStudioAgentToolRisk::ECONOMIC: return "ECONOMIC";
    case CrowdyStudioAgentToolRisk::IRREVERSIBLE: return "IRREVERSIBLE";
  }
  return "";
}

inline std::optional<CrowdyStudioAgentToolRisk> crowdyStudioAgentToolRiskFromString(std::string_view s) {
  if (s == "READ_ONLY") return CrowdyStudioAgentToolRisk::READ_ONLY;
  if (s == "ROUTINE_WRITE") return CrowdyStudioAgentToolRisk::ROUTINE_WRITE;
  if (s == "WORLD_CONTROL") return CrowdyStudioAgentToolRisk::WORLD_CONTROL;
  if (s == "DESTRUCTIVE") return CrowdyStudioAgentToolRisk::DESTRUCTIVE;
  if (s == "TRUST_CONSENT") return CrowdyStudioAgentToolRisk::TRUST_CONSENT;
  if (s == "ECONOMIC") return CrowdyStudioAgentToolRisk::ECONOMIC;
  if (s == "IRREVERSIBLE") return CrowdyStudioAgentToolRisk::IRREVERSIBLE;
  return std::nullopt;
}

enum class CrowdyStudioCommonStatus {
  DRAFT,
  PUBLISHED,
  ARCHIVED,
};

inline constexpr std::string_view toString(CrowdyStudioCommonStatus v) {
  switch (v) {
    case CrowdyStudioCommonStatus::DRAFT: return "DRAFT";
    case CrowdyStudioCommonStatus::PUBLISHED: return "PUBLISHED";
    case CrowdyStudioCommonStatus::ARCHIVED: return "ARCHIVED";
  }
  return "";
}

inline std::optional<CrowdyStudioCommonStatus> crowdyStudioCommonStatusFromString(std::string_view s) {
  if (s == "DRAFT") return CrowdyStudioCommonStatus::DRAFT;
  if (s == "PUBLISHED") return CrowdyStudioCommonStatus::PUBLISHED;
  if (s == "ARCHIVED") return CrowdyStudioCommonStatus::ARCHIVED;
  return std::nullopt;
}

enum class CrowdyStudioFileProvenance {
  AUTHORED,
  LIBRARY,
  COMMON,
};

inline constexpr std::string_view toString(CrowdyStudioFileProvenance v) {
  switch (v) {
    case CrowdyStudioFileProvenance::AUTHORED: return "AUTHORED";
    case CrowdyStudioFileProvenance::LIBRARY: return "LIBRARY";
    case CrowdyStudioFileProvenance::COMMON: return "COMMON";
  }
  return "";
}

inline std::optional<CrowdyStudioFileProvenance> crowdyStudioFileProvenanceFromString(std::string_view s) {
  if (s == "AUTHORED") return CrowdyStudioFileProvenance::AUTHORED;
  if (s == "LIBRARY") return CrowdyStudioFileProvenance::LIBRARY;
  if (s == "COMMON") return CrowdyStudioFileProvenance::COMMON;
  return std::nullopt;
}

enum class CrowdyStudioGitHubBindInitial {
  PUSH_PROJECT,
  TAKE_REPOSITORY,
};

inline constexpr std::string_view toString(CrowdyStudioGitHubBindInitial v) {
  switch (v) {
    case CrowdyStudioGitHubBindInitial::PUSH_PROJECT: return "PUSH_PROJECT";
    case CrowdyStudioGitHubBindInitial::TAKE_REPOSITORY: return "TAKE_REPOSITORY";
  }
  return "";
}

inline std::optional<CrowdyStudioGitHubBindInitial> crowdyStudioGitHubBindInitialFromString(std::string_view s) {
  if (s == "PUSH_PROJECT") return CrowdyStudioGitHubBindInitial::PUSH_PROJECT;
  if (s == "TAKE_REPOSITORY") return CrowdyStudioGitHubBindInitial::TAKE_REPOSITORY;
  return std::nullopt;
}

enum class CrowdyStudioGitHubLayoutKind {
  STUDIO_CRATES,
  CONSTRUCT_GAME,
};

inline constexpr std::string_view toString(CrowdyStudioGitHubLayoutKind v) {
  switch (v) {
    case CrowdyStudioGitHubLayoutKind::STUDIO_CRATES: return "STUDIO_CRATES";
    case CrowdyStudioGitHubLayoutKind::CONSTRUCT_GAME: return "CONSTRUCT_GAME";
  }
  return "";
}

inline std::optional<CrowdyStudioGitHubLayoutKind> crowdyStudioGitHubLayoutKindFromString(std::string_view s) {
  if (s == "STUDIO_CRATES") return CrowdyStudioGitHubLayoutKind::STUDIO_CRATES;
  if (s == "CONSTRUCT_GAME") return CrowdyStudioGitHubLayoutKind::CONSTRUCT_GAME;
  return std::nullopt;
}

enum class CrowdyStudioImportSource {
  LIBRARY,
  COMMON,
};

inline constexpr std::string_view toString(CrowdyStudioImportSource v) {
  switch (v) {
    case CrowdyStudioImportSource::LIBRARY: return "LIBRARY";
    case CrowdyStudioImportSource::COMMON: return "COMMON";
  }
  return "";
}

inline std::optional<CrowdyStudioImportSource> crowdyStudioImportSourceFromString(std::string_view s) {
  if (s == "LIBRARY") return CrowdyStudioImportSource::LIBRARY;
  if (s == "COMMON") return CrowdyStudioImportSource::COMMON;
  return std::nullopt;
}

enum class CrowdyStudioPairingPreference {
  PAIRED,
  INDEPENDENT,
  SERVER_ONLY,
  CLIENT_ONLY,
};

inline constexpr std::string_view toString(CrowdyStudioPairingPreference v) {
  switch (v) {
    case CrowdyStudioPairingPreference::PAIRED: return "PAIRED";
    case CrowdyStudioPairingPreference::INDEPENDENT: return "INDEPENDENT";
    case CrowdyStudioPairingPreference::SERVER_ONLY: return "SERVER_ONLY";
    case CrowdyStudioPairingPreference::CLIENT_ONLY: return "CLIENT_ONLY";
  }
  return "";
}

inline std::optional<CrowdyStudioPairingPreference> crowdyStudioPairingPreferenceFromString(std::string_view s) {
  if (s == "PAIRED") return CrowdyStudioPairingPreference::PAIRED;
  if (s == "INDEPENDENT") return CrowdyStudioPairingPreference::INDEPENDENT;
  if (s == "SERVER_ONLY") return CrowdyStudioPairingPreference::SERVER_ONLY;
  if (s == "CLIENT_ONLY") return CrowdyStudioPairingPreference::CLIENT_ONLY;
  return std::nullopt;
}

enum class CrowdyStudioProjectSource {
  STUDIO,
  GITHUB,
};

inline constexpr std::string_view toString(CrowdyStudioProjectSource v) {
  switch (v) {
    case CrowdyStudioProjectSource::STUDIO: return "STUDIO";
    case CrowdyStudioProjectSource::GITHUB: return "GITHUB";
  }
  return "";
}

inline std::optional<CrowdyStudioProjectSource> crowdyStudioProjectSourceFromString(std::string_view s) {
  if (s == "STUDIO") return CrowdyStudioProjectSource::STUDIO;
  if (s == "GITHUB") return CrowdyStudioProjectSource::GITHUB;
  return std::nullopt;
}

enum class CrowdyStudioTarget {
  SERVER,
  CLIENT,
};

inline constexpr std::string_view toString(CrowdyStudioTarget v) {
  switch (v) {
    case CrowdyStudioTarget::SERVER: return "SERVER";
    case CrowdyStudioTarget::CLIENT: return "CLIENT";
  }
  return "";
}

inline std::optional<CrowdyStudioTarget> crowdyStudioTargetFromString(std::string_view s) {
  if (s == "SERVER") return CrowdyStudioTarget::SERVER;
  if (s == "CLIENT") return CrowdyStudioTarget::CLIENT;
  return std::nullopt;
}

enum class DatacenterServingStatus {
  SERVING,
  NOT_SERVING,
  UNKNOWN,
};

inline constexpr std::string_view toString(DatacenterServingStatus v) {
  switch (v) {
    case DatacenterServingStatus::SERVING: return "SERVING";
    case DatacenterServingStatus::NOT_SERVING: return "NOT_SERVING";
    case DatacenterServingStatus::UNKNOWN: return "UNKNOWN";
  }
  return "";
}

inline std::optional<DatacenterServingStatus> datacenterServingStatusFromString(std::string_view s) {
  if (s == "SERVING") return DatacenterServingStatus::SERVING;
  if (s == "NOT_SERVING") return DatacenterServingStatus::NOT_SERVING;
  if (s == "UNKNOWN") return DatacenterServingStatus::UNKNOWN;
  return std::nullopt;
}

enum class ExecModScope {
  MOD,
  PLAYER,
  GRID,
  LISTING,
  ALL,
};

inline constexpr std::string_view toString(ExecModScope v) {
  switch (v) {
    case ExecModScope::MOD: return "MOD";
    case ExecModScope::PLAYER: return "PLAYER";
    case ExecModScope::GRID: return "GRID";
    case ExecModScope::LISTING: return "LISTING";
    case ExecModScope::ALL: return "ALL";
  }
  return "";
}

inline std::optional<ExecModScope> execModScopeFromString(std::string_view s) {
  if (s == "MOD") return ExecModScope::MOD;
  if (s == "PLAYER") return ExecModScope::PLAYER;
  if (s == "GRID") return ExecModScope::GRID;
  if (s == "LISTING") return ExecModScope::LISTING;
  if (s == "ALL") return ExecModScope::ALL;
  return std::nullopt;
}

enum class FreeTierLevel {
  BASE,
  DOMAIN_,
  PROFILE,
  MEASURED,
  AGREEMENT,
};

inline constexpr std::string_view toString(FreeTierLevel v) {
  switch (v) {
    case FreeTierLevel::BASE: return "BASE";
    case FreeTierLevel::DOMAIN_: return "DOMAIN";
    case FreeTierLevel::PROFILE: return "PROFILE";
    case FreeTierLevel::MEASURED: return "MEASURED";
    case FreeTierLevel::AGREEMENT: return "AGREEMENT";
  }
  return "";
}

inline std::optional<FreeTierLevel> freeTierLevelFromString(std::string_view s) {
  if (s == "BASE") return FreeTierLevel::BASE;
  if (s == "DOMAIN") return FreeTierLevel::DOMAIN_;
  if (s == "PROFILE") return FreeTierLevel::PROFILE;
  if (s == "MEASURED") return FreeTierLevel::MEASURED;
  if (s == "AGREEMENT") return FreeTierLevel::AGREEMENT;
  return std::nullopt;
}

enum class GridClaimPolicy {
  SELF_CLAIM,
  APPROVAL,
  INVITE,
  MARKETPLACE_ONLY,
};

inline constexpr std::string_view toString(GridClaimPolicy v) {
  switch (v) {
    case GridClaimPolicy::SELF_CLAIM: return "SELF_CLAIM";
    case GridClaimPolicy::APPROVAL: return "APPROVAL";
    case GridClaimPolicy::INVITE: return "INVITE";
    case GridClaimPolicy::MARKETPLACE_ONLY: return "MARKETPLACE_ONLY";
  }
  return "";
}

inline std::optional<GridClaimPolicy> gridClaimPolicyFromString(std::string_view s) {
  if (s == "SELF_CLAIM") return GridClaimPolicy::SELF_CLAIM;
  if (s == "APPROVAL") return GridClaimPolicy::APPROVAL;
  if (s == "INVITE") return GridClaimPolicy::INVITE;
  if (s == "MARKETPLACE_ONLY") return GridClaimPolicy::MARKETPLACE_ONLY;
  return std::nullopt;
}

enum class GridOwnerKind {
  USER,
  GROUP,
  ORG,
};

inline constexpr std::string_view toString(GridOwnerKind v) {
  switch (v) {
    case GridOwnerKind::USER: return "USER";
    case GridOwnerKind::GROUP: return "GROUP";
    case GridOwnerKind::ORG: return "ORG";
  }
  return "";
}

inline std::optional<GridOwnerKind> gridOwnerKindFromString(std::string_view s) {
  if (s == "USER") return GridOwnerKind::USER;
  if (s == "GROUP") return GridOwnerKind::GROUP;
  if (s == "ORG") return GridOwnerKind::ORG;
  return std::nullopt;
}

enum class GridTenure {
  OWNED,
  RENTED,
};

inline constexpr std::string_view toString(GridTenure v) {
  switch (v) {
    case GridTenure::OWNED: return "OWNED";
    case GridTenure::RENTED: return "RENTED";
  }
  return "";
}

inline std::optional<GridTenure> gridTenureFromString(std::string_view s) {
  if (s == "OWNED") return GridTenure::OWNED;
  if (s == "RENTED") return GridTenure::RENTED;
  return std::nullopt;
}

enum class HostedGamePublishState {
  STAGING,
  LIVE,
  SUPERSEDED,
  FAILED,
  ABANDONED,
};

inline constexpr std::string_view toString(HostedGamePublishState v) {
  switch (v) {
    case HostedGamePublishState::STAGING: return "STAGING";
    case HostedGamePublishState::LIVE: return "LIVE";
    case HostedGamePublishState::SUPERSEDED: return "SUPERSEDED";
    case HostedGamePublishState::FAILED: return "FAILED";
    case HostedGamePublishState::ABANDONED: return "ABANDONED";
  }
  return "";
}

inline std::optional<HostedGamePublishState> hostedGamePublishStateFromString(std::string_view s) {
  if (s == "STAGING") return HostedGamePublishState::STAGING;
  if (s == "LIVE") return HostedGamePublishState::LIVE;
  if (s == "SUPERSEDED") return HostedGamePublishState::SUPERSEDED;
  if (s == "FAILED") return HostedGamePublishState::FAILED;
  if (s == "ABANDONED") return HostedGamePublishState::ABANDONED;
  return std::nullopt;
}

enum class HostedGameStatus {
  LIVE,
  DISABLED,
  TAKEN_DOWN,
};

inline constexpr std::string_view toString(HostedGameStatus v) {
  switch (v) {
    case HostedGameStatus::LIVE: return "LIVE";
    case HostedGameStatus::DISABLED: return "DISABLED";
    case HostedGameStatus::TAKEN_DOWN: return "TAKEN_DOWN";
  }
  return "";
}

inline std::optional<HostedGameStatus> hostedGameStatusFromString(std::string_view s) {
  if (s == "LIVE") return HostedGameStatus::LIVE;
  if (s == "DISABLED") return HostedGameStatus::DISABLED;
  if (s == "TAKEN_DOWN") return HostedGameStatus::TAKEN_DOWN;
  return std::nullopt;
}

enum class LegalAcceptanceMethod {
  CLICKWRAP,
  IN_GAME,
};

inline constexpr std::string_view toString(LegalAcceptanceMethod v) {
  switch (v) {
    case LegalAcceptanceMethod::CLICKWRAP: return "CLICKWRAP";
    case LegalAcceptanceMethod::IN_GAME: return "IN_GAME";
  }
  return "";
}

inline std::optional<LegalAcceptanceMethod> legalAcceptanceMethodFromString(std::string_view s) {
  if (s == "CLICKWRAP") return LegalAcceptanceMethod::CLICKWRAP;
  if (s == "IN_GAME") return LegalAcceptanceMethod::IN_GAME;
  return std::nullopt;
}

enum class ManagedPlayerDeletion {
  DELETED,
  NOT_FOUND,
  LEGAL_HOLD,
};

inline constexpr std::string_view toString(ManagedPlayerDeletion v) {
  switch (v) {
    case ManagedPlayerDeletion::DELETED: return "DELETED";
    case ManagedPlayerDeletion::NOT_FOUND: return "NOT_FOUND";
    case ManagedPlayerDeletion::LEGAL_HOLD: return "LEGAL_HOLD";
  }
  return "";
}

inline std::optional<ManagedPlayerDeletion> managedPlayerDeletionFromString(std::string_view s) {
  if (s == "DELETED") return ManagedPlayerDeletion::DELETED;
  if (s == "NOT_FOUND") return ManagedPlayerDeletion::NOT_FOUND;
  if (s == "LEGAL_HOLD") return ManagedPlayerDeletion::LEGAL_HOLD;
  return std::nullopt;
}

enum class ParentalConsentFeature {
  VOICE,
  VIDEO,
};

inline constexpr std::string_view toString(ParentalConsentFeature v) {
  switch (v) {
    case ParentalConsentFeature::VOICE: return "VOICE";
    case ParentalConsentFeature::VIDEO: return "VIDEO";
  }
  return "";
}

inline std::optional<ParentalConsentFeature> parentalConsentFeatureFromString(std::string_view s) {
  if (s == "VOICE") return ParentalConsentFeature::VOICE;
  if (s == "VIDEO") return ParentalConsentFeature::VIDEO;
  return std::nullopt;
}

enum class ParentalConsentRequestStatus {
  REQUESTED,
  ALREADY_GRANTED,
  NOT_REQUIRED,
};

inline constexpr std::string_view toString(ParentalConsentRequestStatus v) {
  switch (v) {
    case ParentalConsentRequestStatus::REQUESTED: return "REQUESTED";
    case ParentalConsentRequestStatus::ALREADY_GRANTED: return "ALREADY_GRANTED";
    case ParentalConsentRequestStatus::NOT_REQUIRED: return "NOT_REQUIRED";
  }
  return "";
}

inline std::optional<ParentalConsentRequestStatus> parentalConsentRequestStatusFromString(std::string_view s) {
  if (s == "REQUESTED") return ParentalConsentRequestStatus::REQUESTED;
  if (s == "ALREADY_GRANTED") return ParentalConsentRequestStatus::ALREADY_GRANTED;
  if (s == "NOT_REQUIRED") return ParentalConsentRequestStatus::NOT_REQUIRED;
  return std::nullopt;
}

enum class PaymentProvider {
  STRIPE,
  PAYPAL,
};

inline constexpr std::string_view toString(PaymentProvider v) {
  switch (v) {
    case PaymentProvider::STRIPE: return "STRIPE";
    case PaymentProvider::PAYPAL: return "PAYPAL";
  }
  return "";
}

inline std::optional<PaymentProvider> paymentProviderFromString(std::string_view s) {
  if (s == "STRIPE") return PaymentProvider::STRIPE;
  if (s == "PAYPAL") return PaymentProvider::PAYPAL;
  return std::nullopt;
}

enum class PlayerCodeAcquisitionMode {
  FREE,
  BUY,
  RENT,
  TIME_LIMITED,
  COST_LIMITED,
};

inline constexpr std::string_view toString(PlayerCodeAcquisitionMode v) {
  switch (v) {
    case PlayerCodeAcquisitionMode::FREE: return "FREE";
    case PlayerCodeAcquisitionMode::BUY: return "BUY";
    case PlayerCodeAcquisitionMode::RENT: return "RENT";
    case PlayerCodeAcquisitionMode::TIME_LIMITED: return "TIME_LIMITED";
    case PlayerCodeAcquisitionMode::COST_LIMITED: return "COST_LIMITED";
  }
  return "";
}

inline std::optional<PlayerCodeAcquisitionMode> playerCodeAcquisitionModeFromString(std::string_view s) {
  if (s == "FREE") return PlayerCodeAcquisitionMode::FREE;
  if (s == "BUY") return PlayerCodeAcquisitionMode::BUY;
  if (s == "RENT") return PlayerCodeAcquisitionMode::RENT;
  if (s == "TIME_LIMITED") return PlayerCodeAcquisitionMode::TIME_LIMITED;
  if (s == "COST_LIMITED") return PlayerCodeAcquisitionMode::COST_LIMITED;
  return std::nullopt;
}

enum class PlayerCodeAdmissionState {
  ADMITTED,
  PENDING,
  REVOKED,
};

inline constexpr std::string_view toString(PlayerCodeAdmissionState v) {
  switch (v) {
    case PlayerCodeAdmissionState::ADMITTED: return "ADMITTED";
    case PlayerCodeAdmissionState::PENDING: return "PENDING";
    case PlayerCodeAdmissionState::REVOKED: return "REVOKED";
  }
  return "";
}

inline std::optional<PlayerCodeAdmissionState> playerCodeAdmissionStateFromString(std::string_view s) {
  if (s == "ADMITTED") return PlayerCodeAdmissionState::ADMITTED;
  if (s == "PENDING") return PlayerCodeAdmissionState::PENDING;
  if (s == "REVOKED") return PlayerCodeAdmissionState::REVOKED;
  return std::nullopt;
}

enum class PlayerCodeLicenseMode {
  CLOSED,
  OPEN_SOURCE,
};

inline constexpr std::string_view toString(PlayerCodeLicenseMode v) {
  switch (v) {
    case PlayerCodeLicenseMode::CLOSED: return "CLOSED";
    case PlayerCodeLicenseMode::OPEN_SOURCE: return "OPEN_SOURCE";
  }
  return "";
}

inline std::optional<PlayerCodeLicenseMode> playerCodeLicenseModeFromString(std::string_view s) {
  if (s == "CLOSED") return PlayerCodeLicenseMode::CLOSED;
  if (s == "OPEN_SOURCE") return PlayerCodeLicenseMode::OPEN_SOURCE;
  return std::nullopt;
}

enum class PlayerCodeListingStatus {
  ACTIVE,
  DELISTED,
  KILLED,
};

inline constexpr std::string_view toString(PlayerCodeListingStatus v) {
  switch (v) {
    case PlayerCodeListingStatus::ACTIVE: return "ACTIVE";
    case PlayerCodeListingStatus::DELISTED: return "DELISTED";
    case PlayerCodeListingStatus::KILLED: return "KILLED";
  }
  return "";
}

inline std::optional<PlayerCodeListingStatus> playerCodeListingStatusFromString(std::string_view s) {
  if (s == "ACTIVE") return PlayerCodeListingStatus::ACTIVE;
  if (s == "DELISTED") return PlayerCodeListingStatus::DELISTED;
  if (s == "KILLED") return PlayerCodeListingStatus::KILLED;
  return std::nullopt;
}

enum class PlayerCodeOwnerKind {
  USER,
  ORG,
};

inline constexpr std::string_view toString(PlayerCodeOwnerKind v) {
  switch (v) {
    case PlayerCodeOwnerKind::USER: return "USER";
    case PlayerCodeOwnerKind::ORG: return "ORG";
  }
  return "";
}

inline std::optional<PlayerCodeOwnerKind> playerCodeOwnerKindFromString(std::string_view s) {
  if (s == "USER") return PlayerCodeOwnerKind::USER;
  if (s == "ORG") return PlayerCodeOwnerKind::ORG;
  return std::nullopt;
}

enum class PriceBandBasis {
  VOLUME,
  RATE,
};

inline constexpr std::string_view toString(PriceBandBasis v) {
  switch (v) {
    case PriceBandBasis::VOLUME: return "VOLUME";
    case PriceBandBasis::RATE: return "RATE";
  }
  return "";
}

inline std::optional<PriceBandBasis> priceBandBasisFromString(std::string_view s) {
  if (s == "VOLUME") return PriceBandBasis::VOLUME;
  if (s == "RATE") return PriceBandBasis::RATE;
  return std::nullopt;
}

enum class ProjectLogicLocation {
  CLIENTS,
  LIGHT_SERVER_CODE,
  FULL_SERVER_SIMULATION,
};

inline constexpr std::string_view toString(ProjectLogicLocation v) {
  switch (v) {
    case ProjectLogicLocation::CLIENTS: return "CLIENTS";
    case ProjectLogicLocation::LIGHT_SERVER_CODE: return "LIGHT_SERVER_CODE";
    case ProjectLogicLocation::FULL_SERVER_SIMULATION: return "FULL_SERVER_SIMULATION";
  }
  return "";
}

inline std::optional<ProjectLogicLocation> projectLogicLocationFromString(std::string_view s) {
  if (s == "CLIENTS") return ProjectLogicLocation::CLIENTS;
  if (s == "LIGHT_SERVER_CODE") return ProjectLogicLocation::LIGHT_SERVER_CODE;
  if (s == "FULL_SERVER_SIMULATION") return ProjectLogicLocation::FULL_SERVER_SIMULATION;
  return std::nullopt;
}

enum class ProjectProfileStatus {
  INCOMPLETE,
  WAITING_FOR_REVIEW,
  APPROVED,
  DECLINED,
};

inline constexpr std::string_view toString(ProjectProfileStatus v) {
  switch (v) {
    case ProjectProfileStatus::INCOMPLETE: return "INCOMPLETE";
    case ProjectProfileStatus::WAITING_FOR_REVIEW: return "WAITING_FOR_REVIEW";
    case ProjectProfileStatus::APPROVED: return "APPROVED";
    case ProjectProfileStatus::DECLINED: return "DECLINED";
  }
  return "";
}

inline std::optional<ProjectProfileStatus> projectProfileStatusFromString(std::string_view s) {
  if (s == "INCOMPLETE") return ProjectProfileStatus::INCOMPLETE;
  if (s == "WAITING_FOR_REVIEW") return ProjectProfileStatus::WAITING_FOR_REVIEW;
  if (s == "APPROVED") return ProjectProfileStatus::APPROVED;
  if (s == "DECLINED") return ProjectProfileStatus::DECLINED;
  return std::nullopt;
}

enum class ProjectStage {
  PROTOTYPE,
  PRE_PRODUCTION,
  PRODUCTION,
  BETA,
  LIVE,
};

inline constexpr std::string_view toString(ProjectStage v) {
  switch (v) {
    case ProjectStage::PROTOTYPE: return "PROTOTYPE";
    case ProjectStage::PRE_PRODUCTION: return "PRE_PRODUCTION";
    case ProjectStage::PRODUCTION: return "PRODUCTION";
    case ProjectStage::BETA: return "BETA";
    case ProjectStage::LIVE: return "LIVE";
  }
  return "";
}

inline std::optional<ProjectStage> projectStageFromString(std::string_view s) {
  if (s == "PROTOTYPE") return ProjectStage::PROTOTYPE;
  if (s == "PRE_PRODUCTION") return ProjectStage::PRE_PRODUCTION;
  if (s == "PRODUCTION") return ProjectStage::PRODUCTION;
  if (s == "BETA") return ProjectStage::BETA;
  if (s == "LIVE") return ProjectStage::LIVE;
  return std::nullopt;
}

enum class ProjectWorldShape {
  ONE_WORLD,
  MANY_COPIES,
  UNSURE,
};

inline constexpr std::string_view toString(ProjectWorldShape v) {
  switch (v) {
    case ProjectWorldShape::ONE_WORLD: return "ONE_WORLD";
    case ProjectWorldShape::MANY_COPIES: return "MANY_COPIES";
    case ProjectWorldShape::UNSURE: return "UNSURE";
  }
  return "";
}

inline std::optional<ProjectWorldShape> projectWorldShapeFromString(std::string_view s) {
  if (s == "ONE_WORLD") return ProjectWorldShape::ONE_WORLD;
  if (s == "MANY_COPIES") return ProjectWorldShape::MANY_COPIES;
  if (s == "UNSURE") return ProjectWorldShape::UNSURE;
  return std::nullopt;
}

enum class RateScope {
  SHARED,
  PLAYER,
};

inline constexpr std::string_view toString(RateScope v) {
  switch (v) {
    case RateScope::SHARED: return "SHARED";
    case RateScope::PLAYER: return "PLAYER";
  }
  return "";
}

inline std::optional<RateScope> rateScopeFromString(std::string_view s) {
  if (s == "SHARED") return RateScope::SHARED;
  if (s == "PLAYER") return RateScope::PLAYER;
  return std::nullopt;
}

enum class SafetyCaptureStatus {
  PENDING,
  PARTIAL,
  COMPLETE,
  DISCARDED,
};

inline constexpr std::string_view toString(SafetyCaptureStatus v) {
  switch (v) {
    case SafetyCaptureStatus::PENDING: return "PENDING";
    case SafetyCaptureStatus::PARTIAL: return "PARTIAL";
    case SafetyCaptureStatus::COMPLETE: return "COMPLETE";
    case SafetyCaptureStatus::DISCARDED: return "DISCARDED";
  }
  return "";
}

inline std::optional<SafetyCaptureStatus> safetyCaptureStatusFromString(std::string_view s) {
  if (s == "PENDING") return SafetyCaptureStatus::PENDING;
  if (s == "PARTIAL") return SafetyCaptureStatus::PARTIAL;
  if (s == "COMPLETE") return SafetyCaptureStatus::COMPLETE;
  if (s == "DISCARDED") return SafetyCaptureStatus::DISCARDED;
  return std::nullopt;
}

enum class SafetyReportReason {
  CHILD_SAFETY,
  HARASSMENT,
  SEXUAL_CONTENT,
  HATE,
  SELF_HARM,
  CHEATING,
  OTHER,
};

inline constexpr std::string_view toString(SafetyReportReason v) {
  switch (v) {
    case SafetyReportReason::CHILD_SAFETY: return "CHILD_SAFETY";
    case SafetyReportReason::HARASSMENT: return "HARASSMENT";
    case SafetyReportReason::SEXUAL_CONTENT: return "SEXUAL_CONTENT";
    case SafetyReportReason::HATE: return "HATE";
    case SafetyReportReason::SELF_HARM: return "SELF_HARM";
    case SafetyReportReason::CHEATING: return "CHEATING";
    case SafetyReportReason::OTHER: return "OTHER";
  }
  return "";
}

inline std::optional<SafetyReportReason> safetyReportReasonFromString(std::string_view s) {
  if (s == "CHILD_SAFETY") return SafetyReportReason::CHILD_SAFETY;
  if (s == "HARASSMENT") return SafetyReportReason::HARASSMENT;
  if (s == "SEXUAL_CONTENT") return SafetyReportReason::SEXUAL_CONTENT;
  if (s == "HATE") return SafetyReportReason::HATE;
  if (s == "SELF_HARM") return SafetyReportReason::SELF_HARM;
  if (s == "CHEATING") return SafetyReportReason::CHEATING;
  if (s == "OTHER") return SafetyReportReason::OTHER;
  return std::nullopt;
}

enum class SafetyReportStatus {
  OPEN,
  RESOLVED,
  ESCALATED,
};

inline constexpr std::string_view toString(SafetyReportStatus v) {
  switch (v) {
    case SafetyReportStatus::OPEN: return "OPEN";
    case SafetyReportStatus::RESOLVED: return "RESOLVED";
    case SafetyReportStatus::ESCALATED: return "ESCALATED";
  }
  return "";
}

inline std::optional<SafetyReportStatus> safetyReportStatusFromString(std::string_view s) {
  if (s == "OPEN") return SafetyReportStatus::OPEN;
  if (s == "RESOLVED") return SafetyReportStatus::RESOLVED;
  if (s == "ESCALATED") return SafetyReportStatus::ESCALATED;
  return std::nullopt;
}

enum class SeatState {
  ACTIVE,
  GRACE,
  ENDED,
  REVOKED,
};

inline constexpr std::string_view toString(SeatState v) {
  switch (v) {
    case SeatState::ACTIVE: return "ACTIVE";
    case SeatState::GRACE: return "GRACE";
    case SeatState::ENDED: return "ENDED";
    case SeatState::REVOKED: return "REVOKED";
  }
  return "";
}

inline std::optional<SeatState> seatStateFromString(std::string_view s) {
  if (s == "ACTIVE") return SeatState::ACTIVE;
  if (s == "GRACE") return SeatState::GRACE;
  if (s == "ENDED") return SeatState::ENDED;
  if (s == "REVOKED") return SeatState::REVOKED;
  return std::nullopt;
}

enum class ServerState {
  Starting,
  ReadyForClients,
  Stopping,
  Offline,
  NearCapacity,
  Full,
};

inline constexpr std::string_view toString(ServerState v) {
  switch (v) {
    case ServerState::Starting: return "Starting";
    case ServerState::ReadyForClients: return "ReadyForClients";
    case ServerState::Stopping: return "Stopping";
    case ServerState::Offline: return "Offline";
    case ServerState::NearCapacity: return "NearCapacity";
    case ServerState::Full: return "Full";
  }
  return "";
}

inline std::optional<ServerState> serverStateFromString(std::string_view s) {
  if (s == "Starting") return ServerState::Starting;
  if (s == "ReadyForClients") return ServerState::ReadyForClients;
  if (s == "Stopping") return ServerState::Stopping;
  if (s == "Offline") return ServerState::Offline;
  if (s == "NearCapacity") return ServerState::NearCapacity;
  if (s == "Full") return ServerState::Full;
  return std::nullopt;
}

enum class TierAccessMode {
  OFF,
  OBSERVE,
  ENFORCE,
};

inline constexpr std::string_view toString(TierAccessMode v) {
  switch (v) {
    case TierAccessMode::OFF: return "OFF";
    case TierAccessMode::OBSERVE: return "OBSERVE";
    case TierAccessMode::ENFORCE: return "ENFORCE";
  }
  return "";
}

inline std::optional<TierAccessMode> tierAccessModeFromString(std::string_view s) {
  if (s == "OFF") return TierAccessMode::OFF;
  if (s == "OBSERVE") return TierAccessMode::OBSERVE;
  if (s == "ENFORCE") return TierAccessMode::ENFORCE;
  return std::nullopt;
}

enum class TierAccessRuleKind {
  EMAIL,
  EMAIL_DOMAIN,
};

inline constexpr std::string_view toString(TierAccessRuleKind v) {
  switch (v) {
    case TierAccessRuleKind::EMAIL: return "EMAIL";
    case TierAccessRuleKind::EMAIL_DOMAIN: return "EMAIL_DOMAIN";
  }
  return "";
}

inline std::optional<TierAccessRuleKind> tierAccessRuleKindFromString(std::string_view s) {
  if (s == "EMAIL") return TierAccessRuleKind::EMAIL;
  if (s == "EMAIL_DOMAIN") return TierAccessRuleKind::EMAIL_DOMAIN;
  return std::nullopt;
}

enum class TierAccessStatus {
  NOT_RESTRICTED,
  GRANTED,
  PENDING_VERIFICATION,
  DENIED,
};

inline constexpr std::string_view toString(TierAccessStatus v) {
  switch (v) {
    case TierAccessStatus::NOT_RESTRICTED: return "NOT_RESTRICTED";
    case TierAccessStatus::GRANTED: return "GRANTED";
    case TierAccessStatus::PENDING_VERIFICATION: return "PENDING_VERIFICATION";
    case TierAccessStatus::DENIED: return "DENIED";
  }
  return "";
}

inline std::optional<TierAccessStatus> tierAccessStatusFromString(std::string_view s) {
  if (s == "NOT_RESTRICTED") return TierAccessStatus::NOT_RESTRICTED;
  if (s == "GRANTED") return TierAccessStatus::GRANTED;
  if (s == "PENDING_VERIFICATION") return TierAccessStatus::PENDING_VERIFICATION;
  if (s == "DENIED") return TierAccessStatus::DENIED;
  return std::nullopt;
}

enum class TierAccessStoredMode {
  OBSERVE,
  ENFORCE,
};

inline constexpr std::string_view toString(TierAccessStoredMode v) {
  switch (v) {
    case TierAccessStoredMode::OBSERVE: return "OBSERVE";
    case TierAccessStoredMode::ENFORCE: return "ENFORCE";
  }
  return "";
}

inline std::optional<TierAccessStoredMode> tierAccessStoredModeFromString(std::string_view s) {
  if (s == "OBSERVE") return TierAccessStoredMode::OBSERVE;
  if (s == "ENFORCE") return TierAccessStoredMode::ENFORCE;
  return std::nullopt;
}

enum class UdpErrorCode {
  NO_ERROR,
  UNKNOWN_ERROR,
  EMAIL_NOT_FOUND,
  BAD_PASSWORD,
  EMAIL_ALREADY_EXISTS,
  INVALID_TOKEN,
  APP_NOT_FOUND,
  UNAUTHORIZED,
  APP_NOT_LOADED,
  EMAIL_TOO_SHORT,
  EMAIL_TOO_LONG,
  PASSWORD_TOO_SHORT,
  PASSWORD_TOO_LONG,
  GAME_TOKEN_WRONG_SIZE,
  NAME_TOO_LONG,
  INVALID_REQUEST,
  EMAIL_INVALID,
  INVALID_TOKEN_LENGTH,
  INVALID_APP_ID,
  CHUNK_NOT_FOUND,
  USER_NOT_AUTHENTICATED,
  INVALID_STATE_DATA,
  USER_NOT_APP_ADMIN,
  GRID_OUTSIDE_ASSIGNMENT,
  NO_MATCHING_GRID_ASSIGNMENT,
  INVALID_GRID_COORDINATES,
  GRID_ALREADY_EXISTS,
  GRID_OVERLAPS_EXISTING,
  GAMERTAG_ALREADY_EXISTS,
  GRID_NOT_FOUND,
  CANNOT_DELETE_DEFAULT_WORLD_GRID,
  GRID_HAS_NESTED_CHILDREN,
  TOKEN_EXPIRED,
  APP_PAUSED,
};

inline constexpr std::string_view toString(UdpErrorCode v) {
  switch (v) {
    case UdpErrorCode::NO_ERROR: return "NO_ERROR";
    case UdpErrorCode::UNKNOWN_ERROR: return "UNKNOWN_ERROR";
    case UdpErrorCode::EMAIL_NOT_FOUND: return "EMAIL_NOT_FOUND";
    case UdpErrorCode::BAD_PASSWORD: return "BAD_PASSWORD";
    case UdpErrorCode::EMAIL_ALREADY_EXISTS: return "EMAIL_ALREADY_EXISTS";
    case UdpErrorCode::INVALID_TOKEN: return "INVALID_TOKEN";
    case UdpErrorCode::APP_NOT_FOUND: return "APP_NOT_FOUND";
    case UdpErrorCode::UNAUTHORIZED: return "UNAUTHORIZED";
    case UdpErrorCode::APP_NOT_LOADED: return "APP_NOT_LOADED";
    case UdpErrorCode::EMAIL_TOO_SHORT: return "EMAIL_TOO_SHORT";
    case UdpErrorCode::EMAIL_TOO_LONG: return "EMAIL_TOO_LONG";
    case UdpErrorCode::PASSWORD_TOO_SHORT: return "PASSWORD_TOO_SHORT";
    case UdpErrorCode::PASSWORD_TOO_LONG: return "PASSWORD_TOO_LONG";
    case UdpErrorCode::GAME_TOKEN_WRONG_SIZE: return "GAME_TOKEN_WRONG_SIZE";
    case UdpErrorCode::NAME_TOO_LONG: return "NAME_TOO_LONG";
    case UdpErrorCode::INVALID_REQUEST: return "INVALID_REQUEST";
    case UdpErrorCode::EMAIL_INVALID: return "EMAIL_INVALID";
    case UdpErrorCode::INVALID_TOKEN_LENGTH: return "INVALID_TOKEN_LENGTH";
    case UdpErrorCode::INVALID_APP_ID: return "INVALID_APP_ID";
    case UdpErrorCode::CHUNK_NOT_FOUND: return "CHUNK_NOT_FOUND";
    case UdpErrorCode::USER_NOT_AUTHENTICATED: return "USER_NOT_AUTHENTICATED";
    case UdpErrorCode::INVALID_STATE_DATA: return "INVALID_STATE_DATA";
    case UdpErrorCode::USER_NOT_APP_ADMIN: return "USER_NOT_APP_ADMIN";
    case UdpErrorCode::GRID_OUTSIDE_ASSIGNMENT: return "GRID_OUTSIDE_ASSIGNMENT";
    case UdpErrorCode::NO_MATCHING_GRID_ASSIGNMENT: return "NO_MATCHING_GRID_ASSIGNMENT";
    case UdpErrorCode::INVALID_GRID_COORDINATES: return "INVALID_GRID_COORDINATES";
    case UdpErrorCode::GRID_ALREADY_EXISTS: return "GRID_ALREADY_EXISTS";
    case UdpErrorCode::GRID_OVERLAPS_EXISTING: return "GRID_OVERLAPS_EXISTING";
    case UdpErrorCode::GAMERTAG_ALREADY_EXISTS: return "GAMERTAG_ALREADY_EXISTS";
    case UdpErrorCode::GRID_NOT_FOUND: return "GRID_NOT_FOUND";
    case UdpErrorCode::CANNOT_DELETE_DEFAULT_WORLD_GRID: return "CANNOT_DELETE_DEFAULT_WORLD_GRID";
    case UdpErrorCode::GRID_HAS_NESTED_CHILDREN: return "GRID_HAS_NESTED_CHILDREN";
    case UdpErrorCode::TOKEN_EXPIRED: return "TOKEN_EXPIRED";
    case UdpErrorCode::APP_PAUSED: return "APP_PAUSED";
  }
  return "";
}

inline std::optional<UdpErrorCode> udpErrorCodeFromString(std::string_view s) {
  if (s == "NO_ERROR") return UdpErrorCode::NO_ERROR;
  if (s == "UNKNOWN_ERROR") return UdpErrorCode::UNKNOWN_ERROR;
  if (s == "EMAIL_NOT_FOUND") return UdpErrorCode::EMAIL_NOT_FOUND;
  if (s == "BAD_PASSWORD") return UdpErrorCode::BAD_PASSWORD;
  if (s == "EMAIL_ALREADY_EXISTS") return UdpErrorCode::EMAIL_ALREADY_EXISTS;
  if (s == "INVALID_TOKEN") return UdpErrorCode::INVALID_TOKEN;
  if (s == "APP_NOT_FOUND") return UdpErrorCode::APP_NOT_FOUND;
  if (s == "UNAUTHORIZED") return UdpErrorCode::UNAUTHORIZED;
  if (s == "APP_NOT_LOADED") return UdpErrorCode::APP_NOT_LOADED;
  if (s == "EMAIL_TOO_SHORT") return UdpErrorCode::EMAIL_TOO_SHORT;
  if (s == "EMAIL_TOO_LONG") return UdpErrorCode::EMAIL_TOO_LONG;
  if (s == "PASSWORD_TOO_SHORT") return UdpErrorCode::PASSWORD_TOO_SHORT;
  if (s == "PASSWORD_TOO_LONG") return UdpErrorCode::PASSWORD_TOO_LONG;
  if (s == "GAME_TOKEN_WRONG_SIZE") return UdpErrorCode::GAME_TOKEN_WRONG_SIZE;
  if (s == "NAME_TOO_LONG") return UdpErrorCode::NAME_TOO_LONG;
  if (s == "INVALID_REQUEST") return UdpErrorCode::INVALID_REQUEST;
  if (s == "EMAIL_INVALID") return UdpErrorCode::EMAIL_INVALID;
  if (s == "INVALID_TOKEN_LENGTH") return UdpErrorCode::INVALID_TOKEN_LENGTH;
  if (s == "INVALID_APP_ID") return UdpErrorCode::INVALID_APP_ID;
  if (s == "CHUNK_NOT_FOUND") return UdpErrorCode::CHUNK_NOT_FOUND;
  if (s == "USER_NOT_AUTHENTICATED") return UdpErrorCode::USER_NOT_AUTHENTICATED;
  if (s == "INVALID_STATE_DATA") return UdpErrorCode::INVALID_STATE_DATA;
  if (s == "USER_NOT_APP_ADMIN") return UdpErrorCode::USER_NOT_APP_ADMIN;
  if (s == "GRID_OUTSIDE_ASSIGNMENT") return UdpErrorCode::GRID_OUTSIDE_ASSIGNMENT;
  if (s == "NO_MATCHING_GRID_ASSIGNMENT") return UdpErrorCode::NO_MATCHING_GRID_ASSIGNMENT;
  if (s == "INVALID_GRID_COORDINATES") return UdpErrorCode::INVALID_GRID_COORDINATES;
  if (s == "GRID_ALREADY_EXISTS") return UdpErrorCode::GRID_ALREADY_EXISTS;
  if (s == "GRID_OVERLAPS_EXISTING") return UdpErrorCode::GRID_OVERLAPS_EXISTING;
  if (s == "GAMERTAG_ALREADY_EXISTS") return UdpErrorCode::GAMERTAG_ALREADY_EXISTS;
  if (s == "GRID_NOT_FOUND") return UdpErrorCode::GRID_NOT_FOUND;
  if (s == "CANNOT_DELETE_DEFAULT_WORLD_GRID") return UdpErrorCode::CANNOT_DELETE_DEFAULT_WORLD_GRID;
  if (s == "GRID_HAS_NESTED_CHILDREN") return UdpErrorCode::GRID_HAS_NESTED_CHILDREN;
  if (s == "TOKEN_EXPIRED") return UdpErrorCode::TOKEN_EXPIRED;
  if (s == "APP_PAUSED") return UdpErrorCode::APP_PAUSED;
  return std::nullopt;
}

}  // namespace crowdy::gen
