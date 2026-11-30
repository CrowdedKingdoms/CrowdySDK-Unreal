#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Templates/PimplPtr.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Queries/Authentication/FCrowdyUserIdentity.h"
#include "Subsystem/CrowdyAccountTypes.h"
#include "CrowdyAuthentication.generated.h"

class UCrowdySDKBridgeSubsystem;
class UCrowdyGameSession;
class UCrowdyAuthSaveGame;
class UCrowdyCppClientSubsystem;
class UCrowdyTeams;
class FCrowdyCppClient;
class FCrowdyLoopbackAuthServer;

/**
 * The app-token fields the sign-in pipeline adopts. Reducing a mint or refresh payload to this plain struct keeps the
 * shared tail (endpoint normalization, refresh scheduling, delegates) written once, whatever produced the token.
 */
struct FCrowdyAppTokenFields
{
	FString AppToken;
	int64   AppGameTokenID = 0;
	/** The user the answer names, 0 when it named none. Only cross-checked against the signed-in user. */
	int64   UserID = 0;
	FString ExpiresAt;
	FString GameApiUrl;
	FString GameApiWsUrl;
	FString LaunchUrl;

	/** The replication server the Game API installed this token on. Empty on a mint and on any rotation that
	 *  named no server, in which case a connection signing with it has to re-assign. */
	FString AuthorizedServerIp4;
	int32   AuthorizedServerClientPort = 0;
};

USTRUCT(BlueprintType)
struct CROWDYSERVICES_API FCrowdyAuthResult
{
	GENERATED_BODY()

	/** Identity SESSION token (management-plane). The SDK stores it; gameplay uses
	 *  the app-scoped token minted from it, not this. */
	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Authentication")
	FString GameToken;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Authentication")
	int64 UserID = 0;
};

/** One legal document a player agrees to before their first gameplay token. */
USTRUCT(BlueprintType)
struct CROWDYSERVICES_API FCrowdyLegalDocument
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Authentication")
	FText Title;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Authentication")
	FString Url;
};

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAuthSuccess, FCrowdyAuthResult, Result);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAuthError, FString, Message);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnLoginLinkSent, bool, bSent);
DECLARE_DYNAMIC_DELEGATE(FOnLegalConsentsRecorded);
DECLARE_DYNAMIC_DELEGATE(FOnPlayerAgeRecorded);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnLegalDocuments, const TArray<FCrowdyLegalDocument>&, Documents);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthLoginEvent, FCrowdyAuthResult, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthLoginFailed, FString, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthRegisterEvent, FCrowdyAuthResult, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthRegisterFailed, FString, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthSessionRestored, FCrowdyAuthResult, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuthSessionRestoreFailed, FString, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnAppTokenRefreshed);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnLegalAcceptanceRequired);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnLegalAcceptanceEnded);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnAgeRequired);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnAgeEntryEnded);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnEmailConfirmationRequired);

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnLoginProvidersReceived, const TArray<FString>&, Providers);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnIdentitiesReceived, const TArray<FCrowdyUserIdentity>&, Identities);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnIdentityLinked, FCrowdyUserIdentity, Identity);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnIdentityUnlinked, bool, bRemoved);

DECLARE_DYNAMIC_DELEGATE(FOnAccountDone);
DECLARE_DYNAMIC_DELEGATE_TwoParams(FOnAccountError, FCrowdyAccountError, Error, FString, Message);
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAppAccessRead, FCrowdyAppAccess, Access);

/*
 * Owns sign-in, the app-token lifecycle, and session persistence. Injected by
 * UCrowdySDKSubsystem during initialization.
 *
 * Crowded Kingdoms uses a two-token model: a sign-in returns an identity SESSION
 * token (management-plane), from which a short-lived app-scoped GAMEPLAY token is
 * minted. Every sign-in method below password Login/Register, social, and the
 * magic-link CompleteLoginLink converges on ONE pipeline:
 *
 *   sign-in -> store SESSION token -> mintAppToken -> store APP token + adopt the
 *   per-app Game endpoints -> fire the success delegate (the SDK then requests UDP
 *   access with the APP token).
 *
 * The SESSION token is the only thing persisted; the APP token stays in memory and
 * is refreshed proactively (before expiry) and reactively (on UDP TOKEN_EXPIRED).
 *
 * For Blueprint, prefer the latent UCrowdyAuth_* nodes (Subsystem/AsyncActions/CrowdyAuthenticationActions.h)
 * over wiring the FOnAuthSuccess/FOnAuthError delegate params below by hand: same calls underneath,
 * single node with Success/Error exec pins.
 */
UCLASS(BlueprintType, meta=(DisplayName="Crowdy Authentication"))
class CROWDYSERVICES_API UCrowdyAuthentication : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	void InjectDependencies(UCrowdyGameSession* InGameSession);

	/** Fires on successful sign-in (password login, dev login, or magic-link). */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthLoginEvent OnLogin;

	/** Fires when a sign-in attempt fails (sign-in or its app-token mint). */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthLoginFailed OnLoginFailed;

	/** Fires on successful registration (account created + signed in). */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthRegisterEvent OnRegister;

	/** Fires when a register attempt fails. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthRegisterFailed OnRegisterFailed;

	/** Fires when a saved session is successfully restored (and re-minted). */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthSessionRestored OnSessionRestored;

	/** Fires when RestoreSession finds no saved data or the token is empty. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAuthSessionRestoreFailed OnSessionRestoreFailed;

	/** Fires after the app-scoped token is rotated (proactive timer or reactive
	 *  recovery). The SDK requests UDP access, so the new token re-assigns the
	 *  Buddy session. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAppTokenRefreshed OnAppTokenRefreshed;

	/**
	 * Fires when the server refuses a gameplay token until the player accepts the legal documents and confirms their
	 * age. The sign-in or token refresh is held, not failed: show GetLegalDocuments with both checkboxes, then call
	 * RecordPlayerConsents on accept (the held sign-in completes through its usual delegates) or
	 * DeclineLegalAcceptance on decline. Fires once per hold: a newer sign-in refused while one is held takes its
	 * place without firing again.
	 */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnLegalAcceptanceRequired OnLegalAcceptanceRequired;

	/** Fires when nothing is held any more, however the hold ended: close a consent prompt here. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnLegalAcceptanceEnded OnLegalAcceptanceEnded;

	/**
	 * Fires when the server refuses a gameplay token until it knows the player's date of birth and country. The sign-in
	 * or token refresh is held, not failed: ask on a neutral screen, then call RecordPlayerAge, or DeclineAgeEntry on
	 * decline. The screen shows no age, picks no answer, and shows the parental line only for a date that makes the
	 * player 13 to 17. The built-in prompt follows these rules unless Show Consent Prompt is off.
	 */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAgeRequired OnAgeRequired;

	/** Fires when the age is no longer being waited for, however that ended: close an age screen here. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnAgeEntryEnded OnAgeEntryEnded;

	/** Fires when a new password account must confirm its email before playing: a sign-in fails, and during play nothing re-mints until the next sign-in. */
	UPROPERTY(BlueprintAssignable, Category="Crowdy SDK|Authentication")
	FOnEmailConfirmationRequired OnEmailConfirmationRequired;

	/**
	 * Record the player's month and year of birth and their country (ISO 3166-1 alpha-2). OnRecorded fires first, then a
	 * held sign-in resumes through its own delegates. A refusal ends the sign-in and offers no retry: OnError has text to
	 * show as it is, and IsAgeEntryLocked stays true for a day. Any other failure leaves the sign-in held.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void RecordPlayerAge(int32 BirthYear, int32 BirthMonth, const FString& CountryCode, bool bParentalConfirmation,
	                     FOnPlayerAgeRecorded OnRecorded, FOnAuthError OnError);

	/** The player declined to give their age: a held sign-in fails. A held refresh is dropped. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void DeclineAgeEntry();

	/** True while a sign-in or refresh waits for the player's age. */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool IsAgeEntryPending() const;

	/** True for a day after an age refusal on this install: do not offer the age screen again. */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool IsAgeEntryLocked() const;

	/** Lifts the lock on this install. For testing a refusal, never for a player. */
	void ClearAgeEntryLock();

	/** The same lock under a name of the caller's, for a screen outside a game instance. */
	static bool IsAgeEntryLockedFor(const FString& Suffix);
	static void LockAgeEntryFor(const FString& Suffix);

	/** True once access was refused as a whole: a screen shows the refusal and offers no retry. */
	bool IsAccessRefused() const { return bAccessRefused; }

	/**
	 * Record the signed-in player's acceptance of the legal documents. Call it only from the player's own explicit
	 * accept: bAcceptLegal must be true or nothing is sent. bAttestAgeOfMajority is passed on and the server ignores it,
	 * now that an age comes from a date of birth. OnRecorded fires first, then a held sign-in resumes and completes through
	 * its own delegates. On failure the sign-in stays held.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void RecordPlayerConsents(bool bAcceptLegal, bool bAttestAgeOfMajority, FOnLegalConsentsRecorded OnRecorded,
	                          FOnAuthError OnError);

	/** The player declined: a held sign-in fails with a player-facing message. A held refresh is dropped. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void DeclineLegalAcceptance();

	/** True while a sign-in or refresh is held waiting for the player's consent. */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool IsLegalAcceptancePending() const;

	/** The platform's documents as this SDK release knew them: use RequestLegalDocuments for a consent screen. */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	static TArray<FCrowdyLegalDocument> GetLegalDocuments();

	/**
	 * The documents a consent screen must link, in display order: the platform's current ones, then this app's own.
	 * Always answers: if the platform's list cannot be read, GetLegalDocuments stands in. RecordPlayerConsents then also
	 * records the app's documents, so call this before showing the screen.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void RequestLegalDocuments(FOnLegalDocuments OnDone);

	/**
	 * Password sign-in. One option among the passwordless methods; returns the
	 * same SESSION token and feeds the same mint pipeline. Persists the SESSION
	 * token on success so RestoreSession can resume later.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void Login(const FString& Email, const FString& Password,
	           FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * Password registration. Creates the account and signs in; feeds the mint
	 * pipeline exactly like Login.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void Register(const FString& Email, const FString& Password,
	              FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * Magic-link step 1: email a one-time sign-in link. OnLinkSent reports sent
	 * (always true; no account enumeration). The token itself arrives only in the
	 * email. RedirectUri is the native loopback the OS hands back to; leave empty
	 * to use the server default.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void RequestLoginLink(const FString& Email, const FString& RedirectUri,
	                      FOnLoginLinkSent OnLinkSent, FOnAuthError OnError);

	/**
	 * Magic-link step 2: complete sign-in with the one-time token from the link.
	 * Feeds the mint pipeline.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void CompleteLoginLink(const FString& Token, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * One-call magic-link sign-in. Opens a loopback listener on 127.0.0.1, requests the email
	 * link with that loopback as the redirect, and completes automatically when the user clicks
	 * the link (its redirect lands on the listener). OnSuccess fires once signed in; OnError on
	 * failure or if the user never returns (timeout). For granular control use RequestLoginLink +
	 * CompleteLoginLink directly.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void BeginMagicLinkSignIn(const FString& Email, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * Query the enabled federated sign-in providers (availableLoginProviders). Public;
	 * use this to build the sign-in UI (which social buttons to show) instead of
	 * hard-coding providers. The dev mock provider appears only under the server bypass.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void GetAvailableLoginProviders(FOnLoginProvidersReceived OnResult, FOnAuthError OnError);

	/**
	 * One-call social (OAuth) sign-in. Opens a loopback listener, calls socialLoginStart to get the
	 * provider authorize URL + CSRF state, opens that URL in the browser, and completes automatically
	 * when the provider redirects back to the listener (socialLoginComplete -> the shared mint
	 * pipeline). Provider comes from GetAvailableLoginProviders (e.g. "google"). Result on OnLogin.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void BeginSocialSignIn(const FString& Provider, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * List the signed-in user's linked sign-in identities (myIdentities). Requires an active session.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void GetMyIdentities(FOnIdentitiesReceived OnResult, FOnAuthError OnError);

	/**
	 * Link an additional social identity to the signed-in account. Runs the same loopback/browser
	 * flow as BeginSocialSignIn, then calls linkIdentity (it does NOT start a new session). Requires
	 * an active session to attach the identity to.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void BeginLinkIdentity(const FString& Provider, FOnIdentityLinked OnResult, FOnAuthError OnError);

	/**
	 * Unlink a federated identity by identityId (from GetMyIdentities). The server refuses to remove
	 * the last remaining sign-in method. Requires an active session.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void UnlinkIdentity(const FString& IdentityId, FOnIdentityUnlinked OnResult, FOnAuthError OnError);

	/** Emails a password-reset link. Works signed out; the answer is the same whether or not Email has an account. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void RequestPasswordReset(const FString& Email, FOnAccountDone OnDone, FOnAccountError OnError);

	/** Emails the address confirmation again. Works signed out; the answer is the same whether or not Email has an account. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void ResendConfirmationEmail(const FString& Email, FOnAccountDone OnDone, FOnAccountError OnError);

	/** Changes the signed-in player's password. The player's other devices are signed out; this one stays signed in. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void ChangePassword(const FString& CurrentPassword, const FString& NewPassword, FOnAccountDone OnDone,
		FOnAccountError OnError);

	/** Adds a password to an account made by magic link or social sign-in. Refused as Password Already Set when it has one. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void AddPassword(const FString& NewPassword, FOnAccountDone OnDone, FOnAccountError OnError);

	/** Deletes the signed-in player's account, then signs out here. Ask the player to confirm first: it cannot be undone. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void DeleteAccount(FOnAccountDone OnDone, FOnAccountError OnError);

	/** Ends every session of the signed-in player on every device, then signs out here. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void SignOutEverywhere(FOnAccountDone OnDone, FOnAccountError OnError);

	/** Reads the signed-in player's access to this app. Works while the app refuses them, so a game can say why. */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void GetMyAccess(FOnAppAccessRead OnResult, FOnAccountError OnError);

	/**
	 * Claims this app's free access for the signed-in player, then finishes signing in. Use it when sign-in was refused
	 * because the player has no access. Never lifts a revoke, and fails when the app has no free tier.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Account")
	void ClaimFreeAccess(FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** Ends this session on the server without waiting for the answer. Sign-out calls it before forgetting the token. */
	void EndServerSession();

	/** Ends the server session SessionToken names, installing that token for this one call. */
	void EndServerSession(const FString& SessionToken);

	/**
	 * Ends the live sign-in, if any, before another replaces it: closes its realtime connection and deletes its actor
	 * records. Call it while that sign-in's app token is still installed.
	 */
	void EndPreviousSignIn();

	/** Broadcast after Delete Account or Sign Out Everywhere ended this session on the server, so the SDK signs out here. */
	FSimpleMulticastDelegate OnServerSessionEnded;

	/**
	 * Rotate the app-scoped token for the current app (refreshAppToken). Called
	 * automatically before expiry; exposed for manual use. On failure it falls
	 * back to re-minting from the SESSION token.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void RefreshAppToken();

	/**
	 * Answer a realtime server's TOKEN_EXPIRED (error 32), which arrives unsigned: at most once every 30 seconds, a
	 * refresh naming the current server, and a re-mint from the stored SESSION token only if that refresh fails.
	 */
	void RecoverExpiredAppToken();

	/** Re-mint at once from the stored SESSION token, for the Game API's own refusal of the app token. */
	void RecoverRejectedAppToken();

	/**
	 * Checks for a previously saved session. If one exists, restores the SESSION
	 * token, re-mints an app token, and fires OnSessionRestored (the SDK then
	 * requests UDP access). Returns false immediately (calling OnError) if no
	 * saved data is found. Call this manually on startup.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	bool RestoreSession(FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/**
	 * Deletes the saved session from disk and cancels the refresh timer. Call this
	 * on logout so the next startup does not attempt to restore a stale token.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void ClearSavedSession();

	/**
	 * Returns true if a non-empty saved session exists on disk.
	 */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool HasSavedSession() const;

	/**
	 * True when this game instance is authenticated right now: a sign-in or a restore ran to completion and its
	 * app-scoped token is held in memory. This is not HasSavedSession, which reports only that a credential exists on
	 * disk: that stays true across a restart, before RestoreSession has succeeded, and after a restore that failed.
	 * Gate a login screen on this one.
	 */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool IsSignedIn() const;

	/**
	 * Stops a sign-in that has not finished: a restore, a password sign-in, an email link or social sign-in waiting for
	 * the browser, or one held for the terms. Only its OnError answers, with "Sign-in cancelled.". A cancelled restore keeps
	 * the saved session for the next launch; a new sign-in that already got its session is signed out of it on the server
	 * and not kept. Does nothing once signed in.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Authentication")
	void CancelSignIn();

	/** True while a sign-in has started and not yet finished, failed or been cancelled. Show a Cancel button on it. */
	UFUNCTION(BlueprintPure, Category="Crowdy SDK|Authentication")
	bool IsSignInPending() const;

#if WITH_DEV_AUTOMATION_TESTS
	/** Runs the sign-in's last step, as a sign-in or a token refresh, with Teams standing in for the game instance's. */
	void ApplyAppTokenForTest(const FCrowdyAppTokenFields& Token, bool bRefresh, UCrowdyTeams* Teams);

	/** Stands in for Initialize on a subsystem built outside a subsystem collection, sending every call to Client. */
	void InitializeForTest(const TSharedPtr<FCrowdyCppClient>& Client, UCrowdyGameSession* InGameSession);

	/** Forgets when a TOKEN_EXPIRED was last answered, so a test can send the next one at once. */
	void ResetExpiryPacingForTest() { LastExpiryRecoverySeconds = 0.0; }

	/** Whether refreshes have stopped naming the current server, as for an API that refuses the argument. */
	bool IsServerNamingDisabledForTest() const { return bRefreshRejectedCurrentServer; }

	/** Mints for a password sign-in that has already stored its session token. */
	void MintForTest(FOnAuthSuccess OnSuccess, FOnAuthError OnError) { DispatchMint(EAuthFlow::Login, OnSuccess, OnError); }

	/** Sends a refresh past RefreshAppToken's in-flight check, so a test can put one behind a sign-in. */
	void RefreshForTest() { DispatchRefresh(); }

	/** Keeps the session vault and the legacy slot a test touches apart from the real ones. */
	void SetInstanceSuffixForTest(const FString& Suffix) { InstanceSuffixForTest = Suffix; }

	// The session token the saved session holds, empty when none is saved.
	FString GetSavedSessionTokenForTest() const;

	bool IsRotationTimerArmedForTest() const { return RefreshTickerHandle.IsValid(); }
	int32 GetRotationRetriesUsedForTest() const { return RotationRetriesUsed; }
	int32 GetServerNamedRefusalsForTest() const { return ServerNamedRefusals; }

	/** Stands in for a browser sign-in that has reserved its loopback port and is waiting to be armed. */
	void SetLoopbackFlowPendingForTest(bool bPending) { bLoopbackFlowPending = bPending; }
	bool IsInteractiveSignInBusyForTest() const { return IsInteractiveSignInBusy(); }
#endif

private:
	/** Which sign-in started a mint, so the pipeline knows which delegate to fire. */
	enum class EAuthFlow : uint8
	{
		Login,
		Register,
		MagicLink,
		LinkRequest, // sends the email link only; not a sign-in of its own
		Social,
		Restore,
		Refresh,   // proactive rotation or reactive recovery; no per-call delegate
	};

	/** A sign-in or refresh whose token the server refused until the player records their consent. */
	struct FHeldConsentFlow
	{
		EAuthFlow Flow = EAuthFlow::Login;
		FOnAuthSuccess OnSuccess;
		FOnAuthError OnError;
		bool bForAge = false;
	};

	/** At most one flow waits for consent or an age; while it does, every rotation trigger is a no-op. */
	TOptional<FHeldConsentFlow> HeldConsentFlow;

	/** Hold Flow until the player answers, announcing it only when the player is not already being asked this. */
	void HoldFlow(bool bForAge, EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError);
	void HoldForLegalAcceptance(EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError) { HoldFlow(false, Flow, OnSuccess, OnError); }
	void HoldForAge(EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError) { HoldFlow(true, Flow, OnSuccess, OnError); }

	/** Resume a held flow after the player answered: OnAnswered first, then the mint it was waiting for. */
	void ResumeHeldFlow(TFunctionRef<void()> OnAnswered);

	FString GetAgeLockKey() const;
	void LockAgeEntry();

	/** Set when the last list of documents included the app's own, so a consent records them too. */
	bool bShownAppDocuments = false;

	/** Release a held flow with Message on its failure delegates, so its caller is always answered. */
	void FailHeldConsentFlow(const TCHAR* Message);

	/** Take the held flow out, announcing that nothing is held any more. */
	FHeldConsentFlow ReleaseHeldConsentFlow();

#if WITH_DEV_AUTOMATION_TESTS
	TWeakPtr<FCrowdyCppClient> ClientForTest;
	FString InstanceSuffixForTest;
#endif

	/** Bumped on logout and on CancelSignIn; a sign-in or mint that began under an earlier value answers too late. */
	int32 SignInGeneration = 0;

	/** What a too-late answer tells its caller: set with every generation bump, to signed out or cancelled. */
	const TCHAR* StaleSignInMessage = nullptr;

	/** Answers only OnError and returns true when the player signed out since Generation was read, so the answer is dropped. */
	bool AbandonStaleSignIn(int32 Generation, const FOnAuthError& OnError);

	/** Player sign-ins started and not yet finished or failed; a refresh is not one. Zeroed when the generation moves. */
	int32 PendingSignIns = 0;

	/** Counts down one pending sign-in when a flow that is not a refresh succeeds or fails. */
	void EndPendingSignIn(EAuthFlow Flow);

	/** A pending sign-in other than a restore saved its new session, replacing whatever was saved before. */
	bool bPendingSignInSavedSession = false;

	struct FHeldSignIn
	{
		int64 UserID = 0;
		FString SessionToken;
		int64 SessionGameTokenID = 0;
	};

	/** The live player's identity while a sign-in over it mints, put back if that mint fails. */
	TOptional<FHeldSignIn> LiveSignIn;

	/** That sign-in's session, saved only once its mint lands. */
	TOptional<FHeldSignIn> PendingSave;

	void AdoptPendingSignIn();
	void RestoreLiveSignIn();

	/** Set while CancelSignIn answers its callers, so a cancel fires no failure event, as a sign-out fires none. */
	bool bCancellingSignIn = false;

	/** Deletes the saved session from disk, the legacy plaintext slot included. */
	void DeleteSavedSessionFiles();

	/** CompleteLoginLink without counting a new sign-in, for the email link's own browser callback. */
	void FinishLoginLink(const FString& Token, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** The reason of the pause the last token answer set, so an answer with no gate lifts only that pause. */
	FString GatePauseReason;

	UPROPERTY()
	UCrowdyGameSession* GameSession = nullptr;

	/** The game instance's teams, or the ones a test stands in. */
	UCrowdyTeams* ResolveTeams() const;
	TWeakObjectPtr<UCrowdyTeams> TeamsOverride;

	/** Loopback HTTP listener for the magic-link / social redirect, created on first use.
	 *  TPimplPtr so a forward-declared type works as a UObject member: the deleter is captured by
	 *  MakePimpl in the .cpp where the type is complete, so the UHT-generated special members never
	 *  delete an incomplete type. */
	TPimplPtr<FCrowdyLoopbackAuthServer> LoopbackServer;

	FTSTicker::FDelegateHandle RefreshTickerHandle;

	/** Stage 1: store the SESSION token, persist it, and kick off the app-token mint. */
	void BeginMintPipeline(const FString& SessionToken, int64 SessionGameTokenID, int64 UserID,
	                       EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** Dispatch mintAppToken (bearer = SESSION token) for the current AppID. */
	void DispatchMint(EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** Dispatch refreshAppToken (bearer = current APP token). */
	void DispatchRefresh();

	/** Stage 2: store the APP token + per-app endpoints, schedule refresh, fire success. */
	void ApplyAppTokenAndFinish(const FCrowdyAppTokenFields& Token, EAuthFlow Flow, FOnAuthSuccess OnSuccess);

	/**
	 * The API client every authentication call is issued on. Null means there is no client host on this game instance
	 * or the client could not be built; the call cannot proceed and the caller reports the failure.
	 */
	FCrowdyCppClient* ResolveAuthClient();

	/**
	 * Resolve which datacenter this app is served from, then run Continue with a client pointed at it.
	 *
	 * Sign-in has to happen where the app lives. The shared origin is a multivalue DNS record over every
	 * datacenter's balancer, so a cold client's first request lands wherever DNS pointed it, and roughly half the
	 * time that is not the datacenter hosting the app; signing in there writes the session in the wrong place and
	 * then mints the app token across a WAN. Asking first is possible precisely because the app id is a build-time
	 * constant, known long before any credential is.
	 *
	 * Resolved once per session and cached, because placement changes only when an operator moves the app. Every
	 * failure path still runs Continue: an unresolvable placement is not a reason to refuse a sign-in, since the
	 * server answers a misplaced request with a redirect the client follows anyway. This only makes that the
	 * exception rather than the rule.
	 *
	 * OnUnavailable runs on the one path that does not reach Continue, so a caller holding something across the
	 * resolve (the social flow reserves a loopback port before calling) can release it. Without it that reservation
	 * would outlive the attempt and refuse every later sign-in as "already in progress".
	 */
	void WithAppEndpointResolved(TFunction<void(FCrowdyCppClient&)> Continue, EAuthFlow Flow, FOnAuthError OnError,
		TFunction<void()> OnUnavailable = TFunction<void()>());

	/** Whether WithAppEndpointResolved has already answered this session, successfully or not. */
	bool bAppEndpointResolved = false;

	/** The game-instance client host, or null outside a game instance. */
	UCrowdyCppClientSubsystem* GetCppClientHost();

	/** Push the tokens the pipeline currently holds onto the client host, so the next call issues under them. */
	void PublishTokensToCppClient();

	/** How many token mints or refreshes are in flight, so overlapping rotations can be debounced. */
	int32 CppRotationsInFlight = 0;

	/**
	 * Marks this subsystem's usable lifetime: created in Initialize, released first in Deinitialize. The API client
	 * lives in a different game-instance subsystem with its own ticker and the two are torn down in no guaranteed
	 * order, so a completion can still arrive after this one has stopped being usable. A weak-object check does not
	 * catch that, because the object is not collected the moment it is deinitialized.
	 */
	TSharedPtr<uint8> LiveSessionToken;

	/**
	 * Wrap a completion so it is dropped once this subsystem is torn down. Without it a late sign-in result would
	 * broadcast during shutdown, and a late token refresh would re-arm the timer Deinitialize just cancelled.
	 */
	template <typename ResultType>
	TFunction<void(ResultType)> GuardSession(TFunction<void(ResultType)> Body) const
	{
		TWeakPtr<uint8> Weak = LiveSessionToken;
		return [Weak, Body = MoveTemp(Body)](ResultType Result)
		{
			if (!Weak.IsValid())
			{
				return;
			}
			Body(MoveTemp(Result));
		};
	}

	/** Fire the failure delegate that matches Flow. */
	void FailFlow(const FString& Message, EAuthFlow Flow, FOnAuthError OnError);

	/** Social step 1 completion: arm the listener against the server's CSRF state, then open the consent page. */
	void OnSocialLoginStarted(const FString& Provider, const FString& AuthorizeUrl, const FString& State,
	                          FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** Link step 1 completion: the same arm-then-open as a social sign-in, ending in a link rather than a session. */
	void OnLinkIdentityStarted(const FString& Provider, const FString& AuthorizeUrl, const FString& State,
	                           FOnIdentityLinked OnResult, FOnAuthError OnError);

	/** Social step 2: socialLoginComplete -> the shared mint pipeline (EAuthFlow::Social -> OnLogin). */
	void CompleteSocialLogin(const FString& Provider, const FString& Code, const FString& State,
	                         FOnAuthSuccess OnSuccess, FOnAuthError OnError);

	/** Link step 2: linkIdentity with the captured code+state (attaches to the current session; no mint). */
	void CompleteLinkIdentity(const FString& Provider, const FString& Code, const FString& State,
	                          FOnIdentityLinked OnResult, FOnAuthError OnError);

	/** True while an interactive (browser/loopback) sign-in or link is mid-flight: from the first
	 *  dispatch until the listener is armed (bLoopbackFlowPending), then while the listener is live
	 *  (LoopbackServer->IsActive()). Serializes the single loopback listener across the magic-link,
	 *  social, and link flows. Game-thread-only, like the rest of this class. */
	bool bLoopbackFlowPending = false;
	bool IsInteractiveSignInBusy() const;

	void ScheduleProactiveRefresh(const FString& ExpiresAtIso8601);
	void CancelProactiveRefresh();

	/** Arm the one-shot app-token rotation timer, replacing whatever it was armed for. */
	void ArmRotationTimer(double DelaySeconds);

	/**
	 * Re-arm rotation a short while after an attempt could not be made or failed. The timer is one-shot, so without
	 * this a single failed attempt would end token rotation for the rest of the session. Bounded: once the attempts
	 * are spent the token is left to expire and is re-minted when the server reports it expired.
	 */
	void ScheduleRotationRetry(const TCHAR* Reason);

	/**
	 * When ErrorCode refuses the player's access (a blocked account, or the app's ACCESS_REVOKED, ACCESS_SUSPENDED or
	 * ACCESS_NOT_GRANTED), ends the session's access with the server's message, stops rotation and returns true. Every
	 * later mint is refused the same way until the access is restored, so none of them is retried.
	 */
	bool NoteAccessRefused(const FString& ErrorCode, const FString& Message, const FString& Until);

	/** When ErrorCode asks for the email to be confirmed, stops rotation, broadcasts OnEmailConfirmationRequired and returns true. */
	bool NoteEmailConfirmationRequired(const FString& ErrorCode);

	/** Forgets a session the server has already ended, then broadcasts OnServerSessionEnded. */
	void ForgetEndedSession();

	/** Set by NoteAccessRefused until a sign-in succeeds; stops token rotation and recovery from re-minting. */
	bool bAccessRefused = false;

	/** Set by NoteEmailConfirmationRequired until a sign-in succeeds; stops token rotation and recovery from re-minting. */
	bool bEmailConfirmationRequired = false;

	/** Rotation attempts spent since the last app token was applied. */
	int32 RotationRetriesUsed = 0;

	/** Server-reported refusals in a row of a rotation that named the current replication server. */
	int32 ServerNamedRefusals = 0;

	/**
	 * Set once those refusals look like the Game API not knowing the argument, after which no later rotation
	 * names a server.
	 *
	 * Naming it needs ck-api v1.83.7; an older API rejects the argument and fails the whole mutation, which
	 * would otherwise cost a failed round trip and a re-mint on every rotation for the life of the session.
	 * Never cleared: a tier does not get newer while a client is running, and re-trying would reintroduce the
	 * cost it exists to avoid.
	 */
	bool bRefreshRejectedCurrentServer = false;

	/** When a TOKEN_EXPIRED was last answered; a later one inside ExpiryRecoveryIntervalSeconds is ignored. */
	double LastExpiryRecoverySeconds = 0.0;
	static constexpr double ExpiryRecoveryIntervalSeconds = 30.0;

	/** True while a mint or refresh response is still pending, used to debounce
	 *  overlapping rotations (e.g. an err-32 storm or a proactive/reactive overlap). */
	bool IsTokenRotationInFlight() const;

	void SaveSession(const FString& SessionToken, int64 SessionGameTokenID, int64 UserID) const;

	/** Read the persisted session: the DPAPI-encrypted vault first, then a legacy plaintext
	 *  slot for one-time migration. Read-only (no writes/scrub); returns a transient save object
	 *  or nullptr. The next SaveSession re-persists encrypted and scrubs the plaintext copy. */
	UCrowdyAuthSaveGame* LoadVaultSave() const;

	/** Full path to this instance's DPAPI-encrypted session vault. */
	FString GetAuthVaultPath() const;

	/** Legacy plaintext SaveGame slot name for one-time migration, scoped like the vault. */
	FString GetLegacyAuthSlotName() const;

	/** Discriminator appended to the vault path/slot so two in-process PIE clients never share one
	 *  session file (both would otherwise restore the same account, conflating identity). Empty
	 *  except under editor PIE, so standalone/packaged keep the original unsuffixed paths. */
	FString GetInstanceSuffix() const;
};
