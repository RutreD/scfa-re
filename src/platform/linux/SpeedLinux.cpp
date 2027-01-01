// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform/speed/Speed.h on Linux, with one of two services:
// - GameMode (https://github.com/FeralInteractive/gamemode), through its library, which is loaded at run time;
// - without it, the performance profile of power-profiles-daemon
//   (https://upower.pages.freedesktop.org/power-profiles-daemon/gdbus-org.freedesktop.UPower.PowerProfiles.html).
// Both let go by themselves of a program that is gone.

#include "platform/speed/Speed.h"

#include <dlfcn.h>
#include <sched.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#include "platform/linux/SystemBus.h"
#include "platform/posix/Freedesktop.h"

namespace platform::speed
{
  namespace
  {
    using linux_desktop::SystemBus;

    /**
     * The daemon's name, and the one of before version 0.20, which newer ones answer to as well.
     */
    constexpr SystemBus::Service kProfiles[] = {
      {"org.freedesktop.UPower.PowerProfiles",
       "/org/freedesktop/UPower/PowerProfiles",
       "org.freedesktop.UPower.PowerProfiles"},
      {"net.hadess.PowerProfiles", "/net/hadess/PowerProfiles", "net.hadess.PowerProfiles"},
    };
    constexpr char kPerformance[] = "performance";
    constexpr char kSaving[] = "power-saver";

    /**
     * Fewer processors than the computer has are what is left to some thread of this program.
     */
    [[nodiscard]] bool SomeThreadHasFewerProcessors()
    {
      const long online = ::sysconf(_SC_NPROCESSORS_ONLN);
      std::error_code error;
      std::filesystem::directory_iterator threads("/proc/self/task", error);
      for (; !error && threads != std::filesystem::directory_iterator(); threads.increment(error)) {
        const std::string name = threads->path().filename().string();
        pid_t thread = 0;
        if (std::from_chars(name.data(), name.data() + name.size(), thread).ec != std::errc{}) {
          continue;
        }
        cpu_set_t processors;
        CPU_ZERO(&processors);
        if (::sched_getaffinity(thread, sizeof(processors), &processors) == 0 && CPU_COUNT(&processors) < online) {
          return true;
        }
      }
      return false;
    }

    /**
     * The client library of GameMode; its daemon is another program.
     */
    class GameMode
    {
    public:
      GameMode()
      {
        void* const library = ::dlopen("libgamemode.so.0", RTLD_NOW | RTLD_LOCAL); // stays open
        if (library == nullptr) {
          return;
        }
        mStart = reinterpret_cast<Call>(::dlsym(library, "real_gamemode_request_start"));
        mEnd = reinterpret_cast<Call>(::dlsym(library, "real_gamemode_request_end"));
        mStatus = reinterpret_cast<Call>(::dlsym(library, "real_gamemode_query_status"));
        mError = reinterpret_cast<Text>(::dlsym(library, "real_gamemode_error_string"));
      }

      [[nodiscard]] bool Here() const
      {
        return mStart != nullptr && mEnd != nullptr && mStatus != nullptr && mError != nullptr;
      }
      /**
       * 0 it is off, 1 it is on for others, 2 it is on for this program, below 0 no answer.
       */
      [[nodiscard]] int Status() const
      {
        return mStatus();
      }
      [[nodiscard]] bool Start() const
      {
        return mStart() == 0;
      }
      void End() const
      {
        (void)mEnd();
      }
      [[nodiscard]] std::string Error() const
      {
        const char* const text = mError();
        return text != nullptr ? text : "";
      }

    private:
      using Call = int (*)();
      using Text = const char* (*)();
      Call mStart = nullptr;
      Call mEnd = nullptr;
      Call mStatus = nullptr;
      Text mError = nullptr;
    };

    /**
     * The performance profile, held as long as the connection to the bus stays.
     */
    class Profile
    {
    public:
      [[nodiscard]] Request::Answer Hold()
      {
        SystemBus::Answer<std::unique_ptr<SystemBus>> bus = SystemBus::Open();
        if (!bus.has_value()) {
          return {false, "no power profiles: " + bus.error()};
        }
        std::string why;
        for (const SystemBus::Service& service : kProfiles) {
          const SystemBus::Answer<std::string> active = (*bus)->Text(service, "ActiveProfile");
          if (!active.has_value()) {
            why = why.empty() ? active.error() : why;
            continue;
          }
          if (*active == kSaving) {
            return {false, "the player chose the power profile " + *active};
          }
          const SystemBus::Answer<std::uint32_t> cookie =
            (*bus)->Number(service, "HoldProfile", {kPerformance, "A match runs", posix::kDesktopAppId});
          if (!cookie.has_value()) {
            return {false, "no performance profile: " + cookie.error()};
          }
          mBus = std::move(*bus);
          mService = &service;
          mCookie = *cookie;
          return Look(); // the daemon takes a hold also when the computer can't follow
        }
        return {false, "no power profiles: " + why};
      }

      void Release()
      {
        if (mBus != nullptr) {
          (void)mBus->Tell(*mService, "ReleaseProfile", mCookie);
          mBus.reset();
        }
      }

      /**
       * A player who picks a profile ends every hold.
       */
      [[nodiscard]] Request::Answer Look()
      {
        const SystemBus::Answer<std::string> active = mBus->Text(*mService, "ActiveProfile");
        if (active.has_value() && *active == kPerformance) {
          return {true, "the performance power profile"};
        }
        mBus.reset();
        return {
          false,
          active.has_value() ? "the power profile is " + *active + " now" : "no power profiles: " + active.error()
        };
      }

    private:
      std::unique_ptr<SystemBus> mBus;
      const SystemBus::Service* mService = nullptr;
      std::uint32_t mCookie = 0;
    };

    /**
     * GameMode or the performance profile, never both, as GameMode sets the profile itself.
     */
    class FullSpeed final : public Request
    {
    public:
      [[nodiscard]] const char* Name() const override
      {
        return "speed for a game";
      }

      [[nodiscard]] Answer Ask(
        const Need&
      ) override
      {
        // What ended during a match was ended by the player or for the game's processors: another window in front is no
        // reason to ask again.
        if (mHolds != Holds::Nothing || mEnded) {
          return mAnswer;
        }
        const std::optional<Answer> gameMode = AskGameMode();
        if (gameMode.has_value()) {
          mAnswer = *gameMode;
        } else {
          mAnswer = mProfile.Hold();
          mHolds = mAnswer.held ? Holds::Profile : Holds::Nothing;
          mAnswer.says = mWhyNot + mAnswer.says;
        }
        return mAnswer;
      }

      void Over() override
      {
        mEnded = false;
      }

      void GiveBack() override
      {
        switch (std::exchange(mHolds, Holds::Nothing)) {
        case Holds::GameMode:
          mGameMode->End();
          break;
        case Holds::Profile:
          mProfile.Release();
          break;
        case Holds::Nothing:
          break;
        }
      }

      [[nodiscard]] Answer Look() override
      {
        if (mHolds == Holds::Profile) {
          const Answer now = mProfile.Look();
          if (!now.held) {
            End(now);
          }
        } else if (mHolds == Holds::GameMode) {
          if (SomeThreadHasFewerProcessors()) { // the daemon looks at its games every few seconds
            mGameMode->End();
            mTakesProcessors = true;
            End({false, kTookProcessors});
          } else if (mGameMode->Status() != 2) {
            End({false, "GameMode let go of it"});
          }
        }
        return mAnswer;
      }

    private:
      enum class Holds
      {
        Nothing,
        GameMode,
        Profile
      };

      static constexpr char kTookProcessors[] =
        "GameMode took processors away from the game's threads, so it was given back (pin_cores in gamemode.ini)";

      void End(
        Answer answer
      )
      {
        mHolds = Holds::Nothing;
        mEnded = true;
        mAnswer = std::move(answer);
      }

      /**
       * Nothing when the performance profile is left to be asked for; mWhyNot says why then.
       */
      [[nodiscard]] std::optional<Answer> AskGameMode()
      {
        mWhyNot.clear();
        if (!mGameMode.has_value()) {
          mGameMode.emplace();
        }
        if (!mGameMode->Here()) {
          return std::nullopt;
        }
        if (mTakesProcessors) { // it would do so in each match
          mWhyNot = std::string(kTookProcessors) + "; ";
          return std::nullopt;
        }
        // What some thread lacks already would look like the daemon's doing.
        if (SomeThreadHasFewerProcessors()) {
          mWhyNot = "without GameMode, as the game may not use every processor; ";
          return std::nullopt;
        }
        const int status = mGameMode->Status();
        if (status == 2) {
          return Answer{false, "the player started the game with GameMode"};
        }
        if (status < 0 || !mGameMode->Start()) {
          mWhyNot = "without GameMode (" + mGameMode->Error() + "); ";
          return std::nullopt;
        }
        if (SomeThreadHasFewerProcessors()) {
          mGameMode->End();
          mTakesProcessors = true;
          mWhyNot = std::string(kTookProcessors) + "; ";
          return std::nullopt;
        }
        mHolds = Holds::GameMode;
        return Answer{true, "GameMode"};
      }

      std::optional<GameMode> mGameMode; // made on the request's thread: opening a library reads files
      Profile mProfile;
      Holds mHolds = Holds::Nothing;
      bool mEnded = false; ///< somebody ended it during this match
      bool mTakesProcessors = false;
      Answer mAnswer;
      std::string mWhyNot;
    };
  } // namespace

  std::vector<std::unique_ptr<Request>> SystemRequests()
  {
    std::vector<std::unique_ptr<Request>> requests;
    requests.push_back(std::make_unique<FullSpeed>());
    return requests;
  }

  bool SystemSavesPower()
  {
    const SystemBus::Answer<std::unique_ptr<SystemBus>> bus = SystemBus::Open();
    if (!bus.has_value()) {
      return false;
    }
    return std::ranges::any_of(kProfiles, [&](const SystemBus::Service& service) {
      return (*bus)->Text(service, "ActiveProfile") == SystemBus::Answer<std::string>(kSaving);
    });
  }
} // namespace platform::speed
