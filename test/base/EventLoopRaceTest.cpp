// Copyright (c) 2026 Nevermore-. All rights reserved.

#include "Awaitable.hpp"
#include "EventLoop.h"
#include "Task.hpp"

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace {

using slark::CompletionAwaiter;
using slark::EventLoop;
using slark::FdInterest;
using slark::ResumeGate;
using slark::Task;

Task<void> suspendedOn(std::shared_ptr<CompletionAwaiter<void>> awaiter) {
    co_await *awaiter;
}

struct LoopFixture {
    EventLoop loop;
    std::thread thread;

    LoopFixture() {
        thread = std::thread([this] { loop.run(); });
        while (!loop.isRunning()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    ~LoopFixture() {
        loop.stop();
        thread.join();
    }
};

struct SocketPair {
    int fds[2] = {-1, -1};

    bool open() {
        return ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
    }

    ~SocketPair() {
        close();
    }

    void close() {
        for (auto& fd : fds) {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
        }
    }
};

std::shared_ptr<ResumeGate> makeGate(Task<void>& task,
                                     std::shared_ptr<CompletionAwaiter<void>> awaiter) {
    task = suspendedOn(std::move(awaiter));
    task.resume();
    return slark::makeResumeGate(task.getHandle());
}

struct ReentrantState {
    EventLoop loop;
    SocketPair sockets;
    Task<void> task;
    std::atomic<bool> resumed{false};
};

Task<void> reenterLoopAfterTerminal(ReentrantState* state,
                                    int fd,
                                    std::shared_ptr<CompletionAwaiter<void>> awaiter) {
    co_await *awaiter;
    state->loop.unregisterFd(fd);
    state->resumed.store(true, std::memory_order_release);
}

bool waitDone(const Task<void>& task, int32_t timeoutMs = 2000) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!task.isDone() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return task.isDone();
}

}  // namespace

TEST(EventLoopRaceTest, RegisterCancelRegisterSameFdSameInterest) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    fx.loop.registerFd(sp.fds[0]);

    auto awaiter1 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task1;
    auto gate1 = makeGate(task1, awaiter1);
    auto reg1 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate1);
    fx.loop.setReadable(sp.fds[0], true);
    gate1->arm();
    reg1.cancel();

    auto awaiter2 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task2;
    auto gate2 = makeGate(task2, awaiter2);
    auto reg2 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate2);
    fx.loop.setReadable(sp.fds[0], true);
    gate2->arm();

    ASSERT_EQ(::write(sp.fds[1], "x", 1), 1);
    EXPECT_TRUE(waitDone(task2)) << "a waiter registered the second time must be woken by incoming data";
    reg2.cancel();
}

TEST(EventLoopRaceTest, UnregisterContinuationWithExpectedGateKeepsNewWaiter) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    fx.loop.registerFd(sp.fds[0]);

    auto awaiter1 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task1;
    auto gate1 = makeGate(task1, awaiter1);
    auto reg1 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate1);
    fx.loop.setReadable(sp.fds[0], true);
    gate1->arm();
    fx.loop.unregisterContinuation(sp.fds[0], FdInterest::Read, gate1);

    auto awaiter2 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task2;
    auto gate2 = makeGate(task2, awaiter2);
    auto reg2 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate2);
    fx.loop.setReadable(sp.fds[0], true);
    gate2->arm();

    ASSERT_EQ(::write(sp.fds[1], "y", 1), 1);
    EXPECT_TRUE(waitDone(task2)) << "a new waiter must still wake after expectedGate is unregistered";
    reg2.cancel();
}

TEST(EventLoopRaceTest, FdCloseThenReuseDoesNotSignalOldWaiter) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    int32_t fdToReuse = sp.fds[0];
    fx.loop.registerFd(fdToReuse);

    auto awaiter1 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task1;
    auto gate1 = makeGate(task1, awaiter1);
    auto reg1 = fx.loop.registerContinuation(fdToReuse, FdInterest::Read, gate1);
    fx.loop.setReadable(fdToReuse, true);
    gate1->arm();

    fx.loop.unregisterContinuation(fdToReuse, FdInterest::Read, gate1);
    sp.close();

    SocketPair sp2;
    ASSERT_TRUE(sp2.open());
    if (sp2.fds[0] != fdToReuse) {
        return;
    }
    fx.loop.registerFd(fdToReuse);

    auto awaiter2 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task2;
    auto gate2 = makeGate(task2, awaiter2);
    auto reg2 = fx.loop.registerContinuation(fdToReuse, FdInterest::Read, gate2);
    fx.loop.setReadable(fdToReuse, true);
    gate2->arm();

    ASSERT_EQ(::write(sp2.fds[1], "z", 1), 1);
    EXPECT_TRUE(waitDone(task2)) << "a new waiter must wake normally after the fd is reused";
    reg2.cancel();
}

TEST(EventLoopRaceTest, UnregisterFdSignalsTerminalOutsideLock) {
    auto state = std::make_shared<ReentrantState>();
    ASSERT_TRUE(state->sockets.open());
    const int fd = state->sockets.fds[0];
    state->loop.registerFd(fd);

    auto awaiter = std::make_shared<CompletionAwaiter<void>>();
    state->task = reenterLoopAfterTerminal(state.get(), fd, awaiter);
    state->task.resume();
    auto gate = slark::makeResumeGate(state->task.getHandle());
    auto registration = state->loop.registerContinuation(fd, FdInterest::Read, gate);
    gate->arm();

    auto completed = std::make_shared<std::atomic<bool>>(false);
    std::thread([state, fd, completed] {
        state->loop.unregisterFd(fd);
        completed->store(true, std::memory_order_release);
    }).detach();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!completed->load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(completed->load(std::memory_order_acquire))
        << "terminal resume re-entered EventLoop while unregisterFd held fdMutex_";
    EXPECT_TRUE(state->resumed.load(std::memory_order_acquire));
    state->loop.unregisterFd(fd);
}

TEST(EventLoopRaceTest, ReplacingWaiterSignalsTerminalOutsideLock) {
    auto state = std::make_shared<ReentrantState>();
    ASSERT_TRUE(state->sockets.open());
    const int fd = state->sockets.fds[0];
    state->loop.registerFd(fd);

    auto awaiter = std::make_shared<CompletionAwaiter<void>>();
    state->task = reenterLoopAfterTerminal(state.get(), fd, awaiter);
    state->task.resume();
    auto gate = slark::makeResumeGate(state->task.getHandle());
    auto registration = state->loop.registerContinuation(fd, FdInterest::Read, gate);
    gate->arm();

    auto completed = std::make_shared<std::atomic<bool>>(false);
    std::thread([state, fd, completed] {
        (void)state->loop.registerContinuation(fd, FdInterest::Read, {});
        completed->store(true, std::memory_order_release);
    }).detach();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!completed->load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(completed->load(std::memory_order_acquire))
        << "replacement resumed the old waiter while holding fdMutex_";
    EXPECT_TRUE(state->resumed.load(std::memory_order_acquire));
    state->loop.unregisterFd(fd);
}

TEST(EventLoopRaceTest, SecondWaiterOnTheSameFdAndDirectionEndsTheFirstAsNotReady) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    fx.loop.registerFd(sp.fds[0]);

    auto awaiter1 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task1;
    auto gate1 = makeGate(task1, awaiter1);
    auto reg1 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate1);
    fx.loop.setReadable(sp.fds[0], true);
    gate1->arm();

    auto awaiter2 = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task2;
    auto gate2 = makeGate(task2, awaiter2);
    auto reg2 = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate2);
    fx.loop.setReadable(sp.fds[0], true);
    gate2->arm();

    EXPECT_TRUE(waitDone(task1)) << "the replaced waiter is released, never left parked";
    EXPECT_TRUE(gate1->consumeNotReady()) << "replacement reaches the old waiter as a terminal notice";
    EXPECT_FALSE(task2.isDone()) << "the new waiter stays registered until its fd is ready";

    ASSERT_EQ(::write(sp.fds[1], "x", 1), 1);
    EXPECT_TRUE(waitDone(task2));
    EXPECT_FALSE(gate2->consumeNotReady()) << "readiness is not a terminal notice";
    reg2.cancel();
}

TEST(EventLoopRaceTest, ReadAndWriteWaitersOnTheSameFdAreIndependent) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    fx.loop.registerFd(sp.fds[0]);

    auto readAwaiter = std::make_shared<CompletionAwaiter<void>>();
    Task<void> readTask;
    auto readGate = makeGate(readTask, readAwaiter);
    auto readReg = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, readGate);
    fx.loop.setReadable(sp.fds[0], true);
    readGate->arm();

    auto writeAwaiter = std::make_shared<CompletionAwaiter<void>>();
    Task<void> writeTask;
    auto writeGate = makeGate(writeTask, writeAwaiter);
    auto writeReg = fx.loop.registerContinuation(sp.fds[0], FdInterest::Write, writeGate);
    fx.loop.setWritable(sp.fds[0], true);
    writeGate->arm();

    EXPECT_TRUE(waitDone(writeTask)) << "an idle socket is writable";
    EXPECT_FALSE(readTask.isDone()) << "a write waiter must not displace the read waiter";
    EXPECT_FALSE(readGate->consumeNotReady());

    ASSERT_EQ(::write(sp.fds[1], "x", 1), 1);
    EXPECT_TRUE(waitDone(readTask));
    readReg.cancel();
}

TEST(EventLoopRaceTest, DispatchAndRegisterInterleaving) {
    LoopFixture fx;
    SocketPair sp;
    ASSERT_TRUE(sp.open());
    fx.loop.registerFd(sp.fds[0]);

    std::atomic<bool> stop{false};
    std::thread registrar([&] {
        auto awaiter = std::make_shared<CompletionAwaiter<void>>();
        Task<void> task;
        auto gate = makeGate(task, awaiter);
        auto reg = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate);
        fx.loop.setReadable(sp.fds[0], true);
        gate->arm();
        while (!stop.load()) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        reg.cancel();
    });

    for (int i = 0; i < 1000; ++i) {
        (void)::write(sp.fds[1], "e", 1);
        // Linux counts each tiny write as a full skb, so the socketpair fills up after a
        // few hundred iterations and the blocking write would stall the test; drain it.
        char drain = 0;
        (void)::read(sp.fds[0], &drain, 1);
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    stop.store(true);
    registrar.join();

    auto awaiter = std::make_shared<CompletionAwaiter<void>>();
    Task<void> task;
    auto gate = makeGate(task, awaiter);
    auto reg = fx.loop.registerContinuation(sp.fds[0], FdInterest::Read, gate);
    fx.loop.setReadable(sp.fds[0], true);
    gate->arm();
    ASSERT_EQ(::write(sp.fds[1], "w", 1), 1);
    EXPECT_TRUE(waitDone(task)) << "after interleaved registration, the waiter interest must not be disabled by an old dispatch";
    reg.cancel();
}
