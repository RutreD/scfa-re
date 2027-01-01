// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho
{
  /**
   * Dispatches the client's pending window events, then runs idle processing until it asks for no more.
   */
  using AppEventPump = void (*)();

  /**
   * Added in our engine implementation: gives the engine the client's event pump. The client sets it during static
   * initialisation (moho/app/WinApp.cpp); a program without a client sets none. Not while another thread can be in
   * `APP_PumpEvents`: the pump is read without a lock.
   */
  void APP_SetEventPump(AppEventPump pump);

  /**
   * Added in our engine implementation: runs the client's event pump, for a sim driver that waits
   * (`CSimDriver::PerformNextEvent`). The only way to it, so that it runs on the main thread alone
   * (`THREAD_GetMainThreadId`): on every other thread, and without a client, this does nothing.
   *
   * The lobby's sim-speed probe has a sim driver on a thread of its own beside the interface (headless/SimProbe.h).
   * macOS ends a program that asks for window events there: https://github.com/Draiget/scfa-re/issues/965
   */
  void APP_PumpEvents();
} // namespace moho
