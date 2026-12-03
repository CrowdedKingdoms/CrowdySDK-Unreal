#include "Platform/CrowdyCppHttpTransport.h"

#include "CrowdyCppBridge.h"
#include "CrowdyCppClient.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Http.h"
#include "HttpConstants.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Templates/SharedPointer.h"

#include <functional>
#include <utility>

THIRD_PARTY_INCLUDES_START
#include "crowdy/core/result.hpp"
THIRD_PARTY_INCLUDES_END

namespace
{
	using crowdy::graphql::HttpOutcome;
	using crowdy::graphql::HttpRequest;
	using crowdy::graphql::HttpResponse;
	using crowdy::graphql::IAsyncHttpTransport;
	using crowdy::graphql::IHttpTransport;

	// A ceiling on the response body the transport will materialize. A malicious
	// or man-in-the-middle server can otherwise return an arbitrarily large body
	// and drive several coexisting multi-gigabyte copies (raw bytes, the GraphQL
	// parse, the decoded FString) to an out-of-memory crash. Generous for any
	// real GraphQL response; availability-only, never a truth-plane concern.
	constexpr int32 MaxResponseBytes = 64 * 1024 * 1024;

	TAutoConsoleVariable<int32> CVarHttp2(
		TEXT("crowdy.net.http2"), 1,
		TEXT("Asks for HTTP/2 on the SDK's own requests, falling back to HTTP/1.1 when the server does not offer it; 0 leaves the engine's HTTP version. LogHttp stays at Error while an SDK request is in flight, because the curl report the engine logs for a failed HTTP/2 request includes its headers, bearer token included."),
		ECVF_Default);

	int32 QuietHttpRequests = 0;
	ELogVerbosity::Type HttpVerbosityBeforeQuiet = ELogVerbosity::NoLogging;

	void ApplyRequestOptions(IHttpRequest& Request)
	{
		const int32 Http2 = CVarHttp2.GetValueOnGameThread();
		static bool bLogged = false;
		if (!bLogged)
		{
			bLogged = true;
			UE_LOG(LogCrowdyCpp, Log, TEXT("SDK requests %s (crowdy.net.http2 %d)."),
				Http2 != 0 ? TEXT("ask for HTTP/2") : TEXT("keep the engine's HTTP version"), Http2);
		}
		if (Http2 == 0)
		{
			return;
		}
		Request.SetOption(HttpRequestOptions::HttpVersion, FHttpConstants::VERSION_2TLS);
	}

	thread_local double* MarkedHandOff = nullptr;

	HttpOutcome ReadOutcome(const FHttpRequestPtr& Sent, const FHttpResponsePtr& Response, const bool bConnectedSuccessfully,
		CrowdyCppTransport::FTransportCounters* Counters)
	{
		HttpOutcome Outcome;
		if (!bConnectedSuccessfully || !Response.IsValid())
		{
			// The GraphQL client turns SocketError into a Network-kind outcome, which counts as no answer.
			Outcome.status = crowdy::Errc::SocketError;
			Outcome.errorMessage = "HTTP request failed";
			UE_LOG(LogCrowdyCpp, Warning, TEXT("HTTP request to %s failed: %s."),
				*Sent->GetURL(), LexToString(Sent->GetFailureReason()));
			return Outcome;
		}

		const TArray<uint8>& Payload = Response->GetContent();
		if (Counters)
		{
			Counters->ResponseBytes.fetch_add(Payload.Num(), std::memory_order_relaxed);
			Counters->Responses.fetch_add(1, std::memory_order_relaxed);
		}
		if (CrowdyCppTransport::WasRedirected(Sent->GetURL(), Sent->GetEffectiveURL()))
		{
			// The engine follows redirects with no switch to stop it, so the answer it fetched is refused instead.
			Outcome.status = crowdy::Errc::SocketError;
			Outcome.errorMessage = "refused an answer from a redirect";
			UE_LOG(LogCrowdyCpp, Warning, TEXT("HTTP request to %s was redirected to %s; its answer is refused."),
				*Sent->GetURL(), *Sent->GetEffectiveURL());
			return Outcome;
		}
		if (Payload.Num() > MaxResponseBytes)
		{
			Outcome.status = crowdy::Errc::SocketError;
			Outcome.errorMessage = "HTTP response exceeds the size limit";
			return Outcome;
		}
		Outcome.status = crowdy::Errc::Ok;
		Outcome.response.status = Response->GetResponseCode();
		if (Payload.Num() > 0)
		{
			Outcome.response.body.assign(reinterpret_cast<const char*>(Payload.GetData()), static_cast<size_t>(Payload.Num()));
		}
		return Outcome;
	}

	// FHttpModule-backed async transport. Requests are issued on the calling
	// thread (the game thread, where requestAsync runs) and FHttpModule delivers
	// OnProcessRequestComplete on the game thread too, so no cross-thread hop is
	// introduced here; the Dispatcher poll() in the client is the marshalling seam.
	class FUnrealAsyncHttpTransport final : public IAsyncHttpTransport
	{
	public:
		explicit FUnrealAsyncHttpTransport(std::shared_ptr<CrowdyCppTransport::FTransportCounters> InCounters)
			: Counters(std::move(InCounters)) {}

		void sendAsync(const HttpRequest& Request, std::function<void(HttpOutcome)> Cb) override
		{
			// The completion callback owns the std::function; a thread-safe shared
			// pointer keeps it alive until the request finishes and lets the
			// copyable UE delegate carry the move-only capture. Every exit path
			// invokes it exactly once so the GraphQL client always completes.
			const TSharedRef<std::function<void(HttpOutcome)>, ESPMode::ThreadSafe> Callback =
				MakeShared<std::function<void(HttpOutcome)>, ESPMode::ThreadSafe>(std::move(Cb));

			if (Request.body.size() > static_cast<size_t>(MAX_int32))
			{
				HttpOutcome Outcome;
				Outcome.status = crowdy::Errc::SocketError;
				Outcome.errorMessage = "request body exceeds the size limit";
				(*Callback)(std::move(Outcome));
				return;
			}

			const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> HttpRequest = CrowdyCppTransport::BuildRequest(Request);
			if (Counters)
			{
				Counters->RequestBytes.fetch_add(static_cast<int64_t>(Request.body.size()), std::memory_order_relaxed);
			}

			// A start that fails can also fire the completion, so the flight is ended by whichever runs first.
			const std::shared_ptr<std::atomic<bool>> bLanded = std::make_shared<std::atomic<bool>>(false);
			auto Land = [SharedCounters = Counters, bLanded]()
			{
				if (bLanded->exchange(true))
				{
					return;
				}
				if (SharedCounters)
				{
					SharedCounters->EndFlight();
				}
				CrowdyCppTransport::EndQuietHttpLog();
			};

			HttpRequest->OnProcessRequestComplete().BindLambda(
				[Callback, SharedCounters = Counters, Land](FHttpRequestPtr Sent, FHttpResponsePtr Response, bool bConnectedSuccessfully)
				{
					Land();
					(*Callback)(ReadOutcome(Sent, Response, bConnectedSuccessfully, SharedCounters.get()));
				});

			if (Counters)
			{
				Counters->BeginFlight();
			}
			CrowdyCppTransport::BeginQuietHttpLog();

			// A synchronous start failure does not always fire the completion delegate, so it is completed here too;
			// the GraphQL client delivers only the first of the two.
			if (!HttpRequest->ProcessRequest())
			{
				Land();
				HttpOutcome Outcome;
				Outcome.status = crowdy::Errc::SocketError;
				Outcome.errorMessage = "failed to start HTTP request";
				(*Callback)(std::move(Outcome));
				return;
			}
			// Only a request the HTTP module accepted is handed off; a failed start records no split.
			CrowdyCppTransport::StampHandOff();
		}

	private:
		std::shared_ptr<CrowdyCppTransport::FTransportCounters> Counters;
	};

#if WITH_DEV_AUTOMATION_TESTS
	// Synchronous transport that returns a fixed response. Wrapped by the inline
	// async adapter so the canned path runs the identical interpret() logic as a
	// real round trip.
	class FCannedSyncTransport final : public IHttpTransport
	{
	public:
		FCannedSyncTransport(std::string InBody, int InStatus,
			std::shared_ptr<CrowdyCppTransport::FCannedRequestCapture> InCapture,
			std::shared_ptr<CrowdyCppTransport::FTransportCounters> InCounters)
			: Body(std::move(InBody)), Status(InStatus), Capture(std::move(InCapture)), Counters(std::move(InCounters)) {}

		HttpResponse send(const HttpRequest& Request) override
		{
			if (Counters)
			{
				Counters->BeginFlight();
			}
			HttpResponse Response = Respond(Request);
			if (Counters)
			{
				Counters->EndFlight();
			}
			return Response;
		}

	private:
		HttpResponse Respond(const HttpRequest& Request)
		{
			if (Capture)
			{
				if (Capture->bStampHandOff)
				{
					CrowdyCppTransport::StampHandOff();
				}
				Capture->bHasRequest = true;
				Capture->Url = Request.url;
				Capture->Body = Request.body;
				Capture->Authorization.clear();
				for (const auto& Header : Request.headers)
				{
					if (Header.first == "Authorization")
					{
						Capture->Authorization = Header.second;
						break;
					}
				}
				if (Capture->OnRequest)
				{
					Capture->OnRequest(Request.url);
				}
				if (Capture->NextScriptedResponse < Capture->ScriptedResponses.size())
				{
					const std::pair<int, std::string>& Scripted =
						Capture->ScriptedResponses[Capture->NextScriptedResponse++];
					return HttpResponse{Scripted.first, Scripted.second};
				}
			}
			return HttpResponse{Status, Body};
		}

		std::string Body;
		int Status;
		std::shared_ptr<CrowdyCppTransport::FCannedRequestCapture> Capture;
		std::shared_ptr<CrowdyCppTransport::FTransportCounters> Counters;
	};
#endif
}

namespace CrowdyCppTransport
{
	FHandOffScope::FHandOffScope(double& InStampSeconds)
		: Previous(MarkedHandOff)
	{
		MarkedHandOff = &InStampSeconds;
	}

	FHandOffScope::~FHandOffScope()
	{
		MarkedHandOff = Previous;
	}

	void StampHandOff()
	{
		if (MarkedHandOff)
		{
			*MarkedHandOff = FPlatformTime::Seconds();
		}
	}

	void BeginQuietHttpLog()
	{
#if !NO_LOGGING
		if (QuietHttpRequests++ > 0)
		{
			return;
		}

		// VeryVerbose already prints every header of every request, so it is a choice this does not overrule.
		HttpVerbosityBeforeQuiet = LogHttp.GetVerbosity();
		if (HttpVerbosityBeforeQuiet > ELogVerbosity::Error && HttpVerbosityBeforeQuiet < ELogVerbosity::VeryVerbose)
		{
			LogHttp.SetVerbosity(ELogVerbosity::Error);
		}
#endif
	}

	void EndQuietHttpLog()
	{
#if !NO_LOGGING
		if (--QuietHttpRequests > 0)
		{
			return;
		}

		// Anything but Error was set by someone else while requests were in flight, and stands.
		if (LogHttp.GetVerbosity() == ELogVerbosity::Error)
		{
			LogHttp.SetVerbosity(HttpVerbosityBeforeQuiet);
		}
#endif
	}

	bool WasRedirected(const FString& RequestedUrl, const FString& EffectiveUrl)
	{
		// Compared loosely, as curl reports the URL it used in its own spelling.
		return !EffectiveUrl.IsEmpty()
			&& !EffectiveUrl.TrimChar(TEXT('/')).Equals(RequestedUrl.TrimChar(TEXT('/')), ESearchCase::IgnoreCase);
	}

	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> BuildRequest(const crowdy::graphql::HttpRequest& Request)
	{
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Built = FHttpModule::Get().CreateRequest();
		ApplyRequestOptions(*Built);
		Built->SetURL(FString(UTF8_TO_TCHAR(Request.url.c_str())));
		Built->SetVerb(FString(UTF8_TO_TCHAR(Request.method.c_str())));
		for (const std::pair<std::string, std::string>& Header : Request.headers)
		{
			Built->SetHeader(FString(UTF8_TO_TCHAR(Header.first.c_str())), FString(UTF8_TO_TCHAR(Header.second.c_str())));
		}

		// The library has no per-request header, and these two are the only calls the platform wants the id on.
		if (CrowdyCppRequestNeedsDeviceId(FUtf8StringView(reinterpret_cast<const UTF8CHAR*>(Request.body.data()), static_cast<int32>(Request.body.size()))))
		{
			Built->SetHeader(TEXT("x-ck-device-id"), CrowdyCppDeviceId());
		}

		// Send the body as raw bytes so the UTF-8 request payload is never
		// re-encoded through an intermediate FString.
		TArray<uint8> Body;
		Body.Append(reinterpret_cast<const uint8*>(Request.body.data()), static_cast<int32>(Request.body.size()));
		Built->SetContent(MoveTemp(Body));

		// A non-positive timeout leaves FHttpModule's own default in place
		// rather than disabling the timeout (SetTimeout(0) would).
		if (Request.timeoutMs > 0)
		{
			Built->SetTimeout(static_cast<float>(Request.timeoutMs) / 1000.0f);
		}
		return Built;
	}

	std::shared_ptr<IAsyncHttpTransport> MakeFHttpTransport(std::shared_ptr<FTransportCounters> Counters)
	{
		return std::make_shared<FUnrealAsyncHttpTransport>(std::move(Counters));
	}

#if WITH_DEV_AUTOMATION_TESTS
	std::shared_ptr<IAsyncHttpTransport> MakeCannedTransport(std::string Body, int Status,
		std::shared_ptr<FCannedRequestCapture> Capture, std::shared_ptr<FTransportCounters> Counters)
	{
		return crowdy::graphql::makeInlineAsyncTransport(std::make_shared<FCannedSyncTransport>(
			std::move(Body), Status, std::move(Capture), std::move(Counters)));
	}
#endif
}
