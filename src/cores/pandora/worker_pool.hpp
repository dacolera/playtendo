#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__x86_64__)
#include <immintrin.h>
#endif

namespace playtendo::pandora {

// Pool pequeno para dividir uma tarefa entre a thread que chama e N
// auxiliares. run(fn) chama fn(id) com id de 0 a size() - 1 (0 e a propria
// chamadora) e so volta quando todas terminaram. As auxiliares esperam
// girando um pouco (tarefas seguidas chegam em microssegundos) e depois
// dormem numa variavel de condicao.
class WorkerPool {
public:
    explicit WorkerPool(unsigned helpers) {
        for (unsigned i = 0; i < helpers; ++i) threads_.emplace_back([this, i] { loop(i + 1); });
    }
    ~WorkerPool() {
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_) t.join();
    }
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    unsigned size() const { return unsigned(threads_.size()) + 1; }

    template <class F>
    void run(F&& fn) {
        if (threads_.empty()) {
            fn(0u);
            return;
        }
        job_ = [](void* ctx, unsigned id) { (*static_cast<F*>(ctx))(id); };
        ctx_ = &fn;
        done_.store(0, std::memory_order_relaxed);
        gen_.fetch_add(1, std::memory_order_seq_cst);
        if (sleeping_.load(std::memory_order_seq_cst) > 0) {
            { std::lock_guard<std::mutex> lk(m_); }
            cv_.notify_all();
        }
        fn(0u);
        const unsigned n = unsigned(threads_.size());
        while (done_.load(std::memory_order_acquire) != n) pause();
    }

private:
    static void pause() {
#if defined(__x86_64__)
        _mm_pause();
#else
        std::this_thread::yield();
#endif
    }

    void loop(unsigned id) {
        uint64_t seen = 0;
        for (;;) {
            uint64_t g = gen_.load(std::memory_order_acquire);
            for (int spin = 0; g == seen && spin < (1 << 15); ++spin) {
                pause();
                g = gen_.load(std::memory_order_acquire);
            }
            if (g == seen) {
                std::unique_lock<std::mutex> lk(m_);
                sleeping_.fetch_add(1, std::memory_order_seq_cst);
                cv_.wait(lk, [&] { return stop_ || gen_.load(std::memory_order_seq_cst) != seen; });
                sleeping_.fetch_sub(1, std::memory_order_seq_cst);
                if (stop_) return;
                g = gen_.load(std::memory_order_acquire);
            }
            seen = g;
            job_(ctx_, id);
            done_.fetch_add(1, std::memory_order_release);
        }
    }

    std::vector<std::thread> threads_;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::atomic<uint64_t> gen_{0};
    std::atomic<unsigned> done_{0};
    std::atomic<unsigned> sleeping_{0};
    void (*job_)(void*, unsigned) = nullptr;
    void* ctx_ = nullptr;
};

} // namespace playtendo::pandora
