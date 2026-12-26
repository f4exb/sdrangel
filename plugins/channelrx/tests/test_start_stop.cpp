// Copyright (C) 2026 SDRangel contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QObject>
#include <QPluginLoader>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "channel/channelapi.h"
#include "device/deviceapi.h"
#include "dsp/basebandsamplesink.h"
#include "dsp/dspengine.h"
#include "plugin/plugininterface.h"

namespace {

thread_local int t_delayAllocationMs = 0;
thread_local bool t_allocationDelayed = false;

} // namespace

// Widen the race window between the m_running check and m_running being set.
// start() does not allocate before checking m_running, so delaying the first
// allocation made by each caller lets the unfixed code pass the guard
// concurrently. The delays are staggered so that each caller that passed the
// guard finishes start() in turn and creates another set of worker threads.
// With the start/stop mutex only the first caller reaches an allocation while
// the others wait for the lock and then observe m_running.
void *operator new(std::size_t size)
{
    if ((t_delayAllocationMs > 0) && !t_allocationDelayed)
    {
        t_allocationDelayed = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(t_delayAllocationMs));
    }

    void *pointer = std::malloc(size ? size : 1);

    if (!pointer) {
        throw std::bad_alloc();
    }

    return pointer;
}

void operator delete(void *pointer) noexcept
{
    std::free(pointer);
}

void operator delete(void *pointer, std::size_t) noexcept
{
    std::free(pointer);
}

namespace {

constexpr int kSkipReturnCode = 77;

struct ThreadSpec
{
    QByteArray prefix;
    int expected;
};

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << std::endl;
    // Do not run destructors for a failed case: with the unfixed code a leaked
    // worker thread can reference the channel while its destructor runs.
    std::_Exit(1);
}

void require(bool condition, const std::string& message)
{
    if (!condition) {
        fail(message);
    }
}

void drainMainEvents()
{
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

int activeWorkerThreads(const QByteArray& prefix)
{
#if defined(Q_OS_LINUX)
    QDir taskDir(QStringLiteral("/proc/self/task"));
    int count = 0;

    for (const QString& tid : taskDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
    {
        QFile comm(taskDir.filePath(tid + QStringLiteral("/comm")));

        if (comm.open(QIODevice::ReadOnly))
        {
            const QByteArray name = comm.readAll().trimmed();

            if (name.startsWith(prefix)) {
                ++count;
            }
        }
    }

    return count;
#else
    (void) prefix;
    return -1;
#endif
}

void waitForThreadCounts(const std::vector<ThreadSpec>& specs, int timeoutMs)
{
    if (activeWorkerThreads(specs.front().prefix) < 0) {
        return;
    }

    QElapsedTimer timer;
    timer.start();

    while (timer.elapsed() < timeoutMs)
    {
        bool matches = true;

        for (const ThreadSpec& spec : specs)
        {
            if (activeWorkerThreads(spec.prefix) != spec.expected)
            {
                matches = false;
                break;
            }
        }

        if (matches) {
            return;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void requireThreadCounts(const std::vector<ThreadSpec>& specs, const std::string& context)
{
    for (const ThreadSpec& spec : specs)
    {
        const int count = activeWorkerThreads(spec.prefix);

        if (count >= 0)
        {
            require(
                count == spec.expected,
                context + ": " + spec.prefix.toStdString() + " thread count is " +
                std::to_string(count) + " (expected " + std::to_string(spec.expected) + ")"
            );
        }
    }
}

class StartCaller : public QThread
{
public:
    StartCaller(
        BasebandSampleSink *sink,
        int delayMs,
        std::atomic<int>& ready,
        std::atomic<int>& go,
        std::atomic<int>& done
    ) :
        m_sink(sink),
        m_delayMs(delayMs),
        m_ready(ready),
        m_go(go),
        m_done(done)
    {
        setObjectName(QStringLiteral("StartStopCaller"));
    }

protected:
    void run() override
    {
        m_ready.fetch_add(1, std::memory_order_release);

        while (!m_go.load(std::memory_order_acquire)) {
        }

        t_delayAllocationMs = m_delayMs;
        t_allocationDelayed = false;
        m_sink->start();
        t_delayAllocationMs = 0;
        m_done.fetch_add(1, std::memory_order_release);
    }

private:
    BasebandSampleSink *m_sink;
    int m_delayMs;
    std::atomic<int>& m_ready;
    std::atomic<int>& m_go;
    std::atomic<int>& m_done;
};

void finishCallers(std::vector<std::unique_ptr<StartCaller>>& callers)
{
    for (std::unique_ptr<StartCaller>& caller : callers) {
        caller->wait();
    }

    callers.clear();
    drainMainEvents();
}

void startConcurrently(
    BasebandSampleSink *sink,
    std::vector<std::unique_ptr<StartCaller>>& callers,
    int callerCount
)
{
    std::atomic<int> ready{0};
    std::atomic<int> go{0};
    std::atomic<int> done{0};
    callers.clear();
    callers.reserve(callerCount);

    for (int i = 0; i < callerCount; ++i) {
        callers.emplace_back(new StartCaller(sink, 200 + (i * 50), ready, go, done));
    }

    for (std::unique_ptr<StartCaller>& caller : callers) {
        caller->start();
    }

    QElapsedTimer readyTimer;
    readyTimer.start();

    while ((ready.load(std::memory_order_acquire) < callerCount) && (readyTimer.elapsed() < 5000)) {
        std::this_thread::yield();
    }

    require(ready.load(std::memory_order_acquire) == callerCount, "concurrent start() caller threads did not start");
    go.store(1, std::memory_order_release);

    QElapsedTimer doneTimer;
    doneTimer.start();

    while ((done.load(std::memory_order_acquire) < callerCount) && (doneTimer.elapsed() < 5000)) {
        std::this_thread::yield();
    }

    require(done.load(std::memory_order_acquire) == callerCount, "concurrent start() calls did not return");
}

void runTest(
    const QString& pluginPath,
    const QString& label,
    const std::vector<ThreadSpec>& specs,
    int iterations
)
{
    const bool canCountThreads = (activeWorkerThreads(specs.front().prefix) >= 0);

    if (!canCountThreads)
    {
        std::cout << "SKIP: " << label.toStdString()
                  << " (thread inspection is only implemented on Linux)" << std::endl;
        std::exit(kSkipReturnCode);
    }

    QPluginLoader loader(pluginPath);
    QObject *root = loader.instance();

    if (!root) {
        fail(label.toStdString() + ": could not load plugin " + pluginPath.toStdString() +
            ": " + loader.errorString().toStdString());
    }

    PluginInterface *plugin = qobject_cast<PluginInterface *>(root);

    if (!plugin) {
        fail(label.toStdString() + ": loaded object does not implement PluginInterface");
    }

    DeviceAPI deviceAPI(DeviceAPI::StreamSingleRx, 0, nullptr, nullptr, nullptr);
    BasebandSampleSink *sink = nullptr;
    ChannelAPI *channel = nullptr;
    plugin->createRxChannel(&deviceAPI, &sink, &channel);

    if (!sink || !channel) {
        fail(label.toStdString() + ": createRxChannel() did not create a channel");
    }

    // The constructor starts the channel. It must have created the expected
    // set of workers.
    waitForThreadCounts(specs, 2000);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    requireThreadCounts(specs, label.toStdString() + ": after constructor");

    // A normal start()/stop() cycle should leave the expected workers and then
    // no workers at all.
    sink->stop();
    drainMainEvents();

    for (const ThreadSpec& spec : specs) {
        waitForThreadCounts({ThreadSpec{spec.prefix, 0}}, 2000);
    }

    for (const ThreadSpec& spec : specs)
    {
        require(
            activeWorkerThreads(spec.prefix) == 0,
            label.toStdString() + ": stop() left " + std::to_string(activeWorkerThreads(spec.prefix)) +
            " " + spec.prefix.toStdString() + " threads"
        );
    }

    sink->start();
    waitForThreadCounts(specs, 2000);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    requireThreadCounts(specs, label.toStdString() + ": after start()");
    sink->stop();
    drainMainEvents();

    for (const ThreadSpec& spec : specs) {
        waitForThreadCounts({ThreadSpec{spec.prefix, 0}}, 2000);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        std::vector<std::unique_ptr<StartCaller>> callers;
        startConcurrently(sink, callers, 4);

        // Give the worker threads created by start() time to enter their event loops.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        requireThreadCounts(specs, label.toStdString() + ": concurrent start() iteration " + std::to_string(iteration));

        sink->stop();
        drainMainEvents();

        for (const ThreadSpec& spec : specs) {
            waitForThreadCounts({ThreadSpec{spec.prefix, 0}}, 2000);
        }

        for (const ThreadSpec& spec : specs)
        {
            require(
                activeWorkerThreads(spec.prefix) == 0,
                label.toStdString() + ": stop() after concurrent start() iteration " +
                std::to_string(iteration) + " left " +
                std::to_string(activeWorkerThreads(spec.prefix)) + " " +
                spec.prefix.toStdString() + " threads"
            );
        }

        finishCallers(callers);
    }

    channel->destroy();
    drainMainEvents();

    for (const ThreadSpec& spec : specs) {
        waitForThreadCounts({ThreadSpec{spec.prefix, 0}}, 2000);
    }

    for (const ThreadSpec& spec : specs)
    {
        require(
            activeWorkerThreads(spec.prefix) == 0,
            label.toStdString() + ": destroy() left " +
            std::to_string(activeWorkerThreads(spec.prefix)) + " " +
            spec.prefix.toStdString() + " threads"
        );
    }

    std::cout << "PASS: " << label.toStdString() << std::endl;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);

    if (argc < 6 || ((argc - 4) % 2) != 0)
    {
        std::cerr << "Usage: " << argv[0]
                  << " <plugin> <label> <iterations> <thread-prefix> <expected> [<thread-prefix> <expected> ...]"
                  << std::endl;
        return 2;
    }

    const QString pluginPath = QString::fromLocal8Bit(argv[1]);
    const QString label = QString::fromLocal8Bit(argv[2]);
    const int iterations = std::atoi(argv[3]);
    std::vector<ThreadSpec> specs;

    for (int i = 4; i + 1 < argc; i += 2)
    {
        specs.push_back(ThreadSpec{
            QByteArray(argv[i]),
            std::atoi(argv[i + 1])
        });
    }

    DSPEngine::instance()->createFFTFactory(QString());
    runTest(pluginPath, label, specs, iterations);
    return 0;
}
