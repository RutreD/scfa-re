// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/mappicture/MapPictureWork.h"

#include <algorithm>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

#include "moho/render/mappicture/MapPictureSharpen.h"

namespace moho::mappicture
{
  struct Workshop::Shared
  {
    FileReader read;
    unsigned threads = 1;
    std::mutex lock;
    std::vector<std::weak_ptr<Order>> orders; // the newest last
    std::thread worker;
    bool working = false; // the worker still takes orders
    std::atomic<bool> stop = false;

    /**
     * Rows in parts, taken by whichever thread is free, until all are done or nobody wants the picture.
     */
    [[nodiscard]] bool Run(
      const int count,
      const std::function<void(int first, int last)>& part,
      const std::function<bool()>& wanted
    ) const
    {
      constexpr int kRows = 16;
      std::atomic<int> next = 0;
      std::atomic<bool> givenUp = false;
      std::mutex errorLock;
      std::exception_ptr error;
      const auto work = [&] {
        try {
          for (int first = 0; (first = next.fetch_add(kRows)) < count;) {
            if (givenUp.load(std::memory_order_relaxed) || !wanted()) {
              givenUp = true;
              return;
            }
            part(first, std::min(first + kRows, count));
          }
        } catch (...) {
          const std::lock_guard<std::mutex> guard(errorLock);
          error = std::current_exception();
          givenUp = true;
        }
      };
      std::vector<std::thread> helpers;
      const unsigned most = std::min(threads, static_cast<unsigned>((count + kRows - 1) / kRows));
      try {
        for (unsigned i = 1; i < most; ++i) {
          helpers.emplace_back(work);
        }
      } catch (const std::exception&) {
        // No more threads to have: those there are do it all.
      }
      work();
      for (std::thread& helper : helpers) {
        helper.join();
      }
      if (error) {
        std::rethrow_exception(error);
      }
      return !givenUp;
    }

    void Make(
      const std::weak_ptr<Order>& ordered
    ) const
    {
      std::string map;
      int side = 0;
      if (const std::shared_ptr<Order> order = ordered.lock()) {
        map = order->map;
        side = order->side;
      }
      const auto wanted = [&] {
        return !stop.load(std::memory_order_relaxed) && !ordered.expired();
      };
      std::vector<std::uint32_t> pixels;
      auto state = Order::State::Failed;
      if (wanted()) {
        try {
          std::vector<char> bytes;
          MapPictureFile file;
          if (const bool there = read(map, bytes); there && !ReadMapPictureFile(bytes, file)) {
            state = Order::State::Refused;
          } else if (there) {
            GroundColour::Colours colours;
            for (std::size_t layer = 0; layer < colours.size(); ++layer) {
              colours[layer] = {128.0f, 128.0f, 128.0f};
              std::vector<char> texture;
              if (!file.layers[layer].empty() && wanted() && read(file.layers[layer], texture)) {
                (void)AverageColour(texture, colours[layer]);
              }
            }
            const RowRunner run = [&](const int count, const std::function<void(int, int)>& part) {
              return Run(count, part, wanted);
            };
            state = Sharpen(file, colours, side, run, pixels) ? Order::State::Ready : Order::State::Refused;
          }
        } catch (const std::exception&) {
          state = Order::State::Failed; // out of memory, or a file gone meanwhile
        }
      }
      if (const std::shared_ptr<Order> order = ordered.lock(); order && !stop) {
        order->pixels = std::move(pixels);
        order->state.store(state, std::memory_order_release);
      }
    }

    void Work()
    {
      for (;;) {
        std::weak_ptr<Order> order;
        {
          const std::lock_guard<std::mutex> guard(lock);
          while (!orders.empty() && orders.back().expired()) {
            orders.pop_back();
          }
          if (orders.empty() || stop) {
            working = false;
            return;
          }
          order = std::move(orders.back());
          orders.pop_back();
        }
        Make(order);
      }
    }
  };

  Workshop::Workshop(
    FileReader read,
    const unsigned threads
  )
    : mShared(std::make_unique<Shared>())
  {
    mShared->read = std::move(read);
    mShared->threads = threads != 0 ? threads : std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 8u);
  }

  Workshop::~Workshop()
  {
    Stop();
  }

  std::shared_ptr<Order> Workshop::Ask(
    const std::string_view map,
    const int side
  )
  {
    auto order = std::make_shared<Order>();
    order->map = map;
    order->side = side;
    const std::lock_guard<std::mutex> guard(mShared->lock);
    std::erase_if(mShared->orders, [](const std::weak_ptr<Order>& waiting) {
      return waiting.expired();
    });
    mShared->orders.push_back(order);
    if (!mShared->working) {
      if (mShared->worker.joinable()) {
        mShared->worker.join(); // it has ended, or is about to: it takes the lock no more
      }
      mShared->stop = false;
      mShared->worker = std::thread([shared = mShared.get()] {
        shared->Work();
      }); // waits for the lock held here
      mShared->working = true;
    }
    return order;
  }

  void Workshop::Stop()
  {
    std::thread worker;
    {
      const std::lock_guard<std::mutex> guard(mShared->lock);
      mShared->stop = true;
      mShared->orders.clear();
      worker = std::move(mShared->worker);
    }
    if (worker.joinable()) {
      worker.join();
    }
  }
} // namespace moho::mappicture
