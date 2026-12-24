// 异步任务管理模块 task_manager.h
/*
  职责：
  - 定义 DDSService 异步任务状态和执行上下文；
  - 提供有界 FIFO 队列、固定 worker 池、结果保存和 request_id 幂等；
  - 提供任务状态查询、有限等待和协作式取消；
  - 不保存或管理任何 DDS 实体，任务函数仍调用既有 Manager。
*/
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

enum class AsyncTaskState
{
    Queued,
    Running,
    Succeeded,
    Failed,
    Cancelled
};

// 任务队列的只读统计快照。它只保存数量，不暴露 Task 对象或队列容器。
struct TaskMetrics
{
    std::size_t queue_capacity = 0;
    std::size_t retained_capacity = 0;
    std::size_t worker_count = 0;
    std::size_t retained = 0;
    std::size_t queued = 0;
    std::size_t running = 0;
    std::size_t succeeded = 0;
    std::size_t failed = 0;
    std::size_t cancelled = 0;
};

// TaskContext 只向任务函数暴露取消检查和进度报告，隐藏内部 Task 对象。
class TaskContext
{
public:
    bool cancellation_requested() const;
    void report_progress(int progress) const;

private:
    friend class TaskManager;
    TaskContext(
        const std::function<bool()>& cancellation_check,
        const std::function<void(int)>& progress_reporter);

    std::function<bool()> cancellation_check_;
    std::function<void(int)> progress_reporter_;
};

class TaskManager
{
public:
    typedef std::function<std::string(TaskContext&)> TaskWork;
    typedef void (*LogCallback)(const std::string& message);

    explicit TaskManager(
        std::size_t queue_capacity = 16,
        std::size_t retained_capacity = 256,
        LogCallback logger = NULL,
        std::size_t worker_count = 1);
    ~TaskManager();

    // signature 用于识别“相同 request_id、相同操作但参数不同”的冲突。
    // work 只在 worker 线程执行；submit 本身只入队并返回受理结果。
    std::string submit(
        const std::string& operation,
        const std::string& request_id,
        const std::string& signature,
        const TaskWork& work);

    std::string status(const std::string& task_id) const;
    std::string list() const;
    std::string wait(const std::string& task_id, unsigned long timeout_ms);
    std::string cancel(const std::string& task_id);
    // 返回当前任务状态分布与容量配置，供资源监控使用。
    TaskMetrics metrics() const;
    void shutdown();

private:
    struct Task;

    static bool terminal(AsyncTaskState state);
    static const char* state_name(AsyncTaskState state);
    static bool payload_succeeded(const std::string& payload);

    std::string normalize_request_id_locked(const std::string& request_id);
    std::string accepted_json_locked(const Task& task, bool duplicate) const;
    std::string snapshot_json_locked(const Task& task, const std::string& query_operation) const;
    std::string error_json(
        const std::string& operation,
        const std::string& error_code,
        const std::string& error,
        bool retryable = false) const;
    void prune_locked();
    void worker_loop();
    void log(const std::string& message) const;

    const std::size_t queue_capacity_;
    const std::size_t retained_capacity_;
    LogCallback logger_;
    mutable std::mutex mutex_;
    // work_available_ 唤醒 worker；task_changed_ 唤醒 wait/status 等观察者。
    std::condition_variable work_available_;
    std::condition_variable task_changed_;
    std::queue<std::shared_ptr<Task> > pending_;
    std::map<std::string, std::shared_ptr<Task> > tasks_;
    std::map<std::string, std::string> request_tasks_;
    std::deque<std::string> creation_order_;
    unsigned long long next_id_;
    bool stopping_;
    std::vector<std::thread> workers_;
};
