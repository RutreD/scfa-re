// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform/speed/Speed.h on Android: the state of the game
// (https://developer.android.com/games/optimize/adpf/gamemode/gamestate-api), which a phone may answer with more speed
// while a match loads and with fewer interruptions while it can't be stopped, and
// the frame rate that the game keeps to (https://developer.android.com/media/optimize/performance/frame-rate).

#include "platform/speed/Speed.h"

#include <format>

#include "platform/posix/AndroidActivity.h"

namespace platform::speed
{
  namespace
  {
    /**
     * android.app.GameState
     */
    constexpr jint kNoGame = 1;
    constexpr jint kCanBeInterrupted = 2;
    constexpr jint kCanNotBeInterrupted = 3;

    /**
     * False when the app did not take it.
     */
    [[nodiscard]] bool Say(
      const bool loading,
      const jint mode
    )
    {
      return android::CallActivity(
        "gameState", "(ZI)V", [&](JNIEnv* const env, const jobject activity, const jmethodID method) {
        env->CallVoidMethod(activity, method, loading ? JNI_TRUE : JNI_FALSE, mode);
      }
      );
    }

    class GameState final : public Request
    {
    public:
      [[nodiscard]] const char* Name() const override
      {
        return "the state of the game";
      }

      [[nodiscard]] Answer Ask(
        const Need& need
      ) override
      {
        mHeld = Say(need.loading, need.others ? kCanNotBeInterrupted : kCanBeInterrupted)
          ? Answer{true,
                   need.loading    ? "a match loads"
                     : need.others ? "a match runs that can't be stopped"
                                   : "a match runs"}
          : Answer{false, "Android did not take it"};
        return mHeld;
      }

      void GiveBack() override
      {
        (void)Say(false, kNoGame);
        mHeld = {};
      }

      [[nodiscard]] Answer Look() override
      {
        return mHeld;
      }

    private:
      Answer mHeld;
    };

    /**
     * The frame rate that the game keeps to, so that Android can choose a rate of the display that fits it.
     */
    class FrameRate final : public Request
    {
    public:
      [[nodiscard]] const char* Name() const override
      {
        return "the frame rate";
      }

      [[nodiscard]] bool TakesFrameRate() const override
      {
        return true;
      }

      /**
       * The keeper never asks this with a rate of 0: it gives back what is held instead.
       */
      [[nodiscard]] Answer Ask(
        const Need& need
      ) override
      {
        mHeld = Want(need.frameRate) ? Answer{true, std::format("Android was asked for {:g} a second", need.frameRate)}
                                     : Answer{false, "Android did not take it"};
        return mHeld;
      }

      void GiveBack() override
      {
        (void)Want(0.0f);
        mHeld = {};
      }

      /**
       * Android has no call that says what became of the wish.
       */
      [[nodiscard]] Answer Look() override
      {
        return mHeld;
      }

    private:
      /**
       * False when the app did not take it.
       */
      [[nodiscard]] static bool Want(
        const float framesPerSecond
      )
      {
        return android::CallActivity(
          "wantFrameRate", "(F)V", [&](JNIEnv* const env, const jobject activity, const jmethodID method) {
          env->CallVoidMethod(activity, method, static_cast<jfloat>(framesPerSecond));
        }
        );
      }

      Answer mHeld;
    };
  } // namespace

  std::vector<std::unique_ptr<Request>> SystemRequests()
  {
    std::vector<std::unique_ptr<Request>> requests;
    requests.push_back(std::make_unique<GameState>());
    requests.push_back(std::make_unique<FrameRate>());
    return requests;
  }

  bool SystemSavesPower()
  {
    jboolean saves = JNI_FALSE;
    (void)android::CallActivity(
      "savesPower", "()Z", [&saves](JNIEnv* const env, const jobject activity, const jmethodID method) {
      saves = env->CallBooleanMethod(activity, method);
    }
    );
    return saves == JNI_TRUE;
  }
} // namespace platform::speed
