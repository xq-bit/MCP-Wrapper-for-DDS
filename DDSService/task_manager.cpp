// 异步任务管理模块 task_manager.cpp
/*
  职责：
  - 实现任务入队、固定 worker 池执行和状态机转换；
  - 保存结构化 JSON 结果供 MCP 断线后再次查询；
  - 实现 request_id 幂等、队列容量、结果保留上限和协作式取消；
  - 输出 task queued/started/succeeded/failed/cancelled 生命周期日志。
*/
#include "task_manager.h"

#include "service_utils.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <sstream>

namespace
{

unsigned long long elapsed_ms(
    const std::chrono::steady_clock::time_point& begin,
    const std::chrono::steady_clock::time_point& end)
{
    return static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(end - begin).count());
}

bool valid_request_id(const std::string& value)
{
    if (value.empty() || value.size() > 128)
        return false;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (ch <= 0x20 || ch == 0x7f)
            return false;
    }
    return true;
}

} // namespace

struct TaskManager::Task
{
    std::string task_id;
    std::string request_id;
    std::string operation;
    std::string signature;
    AsyncTaskState state = AsyncTaskState::Queued;
    int progress = 0;
    bool cancel_requested = false;
    std::string result;
    std::string internal_error;
    TaskWork work;
    std::chrono::steady_clock::time_point created_at;
    std::chrono::steady_clock::time_point started_at;
    std::chrono::steady_clock::time_point finished_at;
};

TaskContext::TaskContext(
    const std::function<bool()>& cancellation_check,
    const std::function<void(int)>& progress_reporter)
    : cancellation_check_(cancellation_check), progress_reporter_(progress_reporter) {}

// 查询任务是否收到取消请求；任务函数应在循环或阻塞点之间主动调用。
bool TaskContext::cancellation_requested() const
{
    return cancellation_check_ && cancellation_check_();
}

// 把任务进度提交给 TaskManager；实际状态更新由管理器加锁完成。
void TaskContext::report_progress(int progress) const
{
    if (progress_reporter_)
        progress_reporter_((std::max)(0, (std::min)(100, progress)));
}

TaskManager::TaskManager(
    std::size_t queue_capacity,
    std::size_t retained_capacity,
    LogCallback logger,
    std::size_t worker_count)
    : queue_capacity_((std::max)(static_cast<std::size_t>(1), queue_capacity)),
      retained_capacity_((std::max)(queue_capacity_, retained_capacity)),
      logger_(logger), next_id_(1), stopping_(false)
{
    const std::size_t count = (std::max)(static_cast<std::size_t>(1), worker_count);
    for (std::size_t index = 0; index < count; ++index)
        workers_.push_back(std::thread(&TaskManager::worker_loop, this));
}

// 析构前停止 worker，确保没有任务仍在访问已销毁的外部对象。
TaskManager::~TaskManager()
{
    shutdown();
}

bool TaskManager::terminal(AsyncTaskState state)
{
    return state == AsyncTaskState::Succeeded ||
           state == AsyncTaskState::Failed ||
           state == AsyncTaskState::Cancelled;
}

const char* TaskManager::state_name(AsyncTaskState state)
{
    switch (state)
    {
    case AsyncTaskState::Queued: return "queued";
    case AsyncTaskState::Running: return "running";
    case AsyncTaskState::Succeeded: return "succeeded";
    case AsyncTaskState::Failed: return "failed";
    case AsyncTaskState::Cancelled: return "cancelled";
    }
    return "unknown";
}

bool TaskManager::payload_succeeded(const std::string& payload)
{
    const std::size_t first = payload.find_first_not_of(" \t\r\n");
    return first != std::string::npos &&
           payload.compare(first, 10, "{\"ok\":true") == 0;
}

void TaskManager::log(const std::string& message) const
{
    if (logger_ != NULL)
        logger_(message);
}

std::string TaskManager::normalize_request_id_locked(const std::string& request_id)
{
    if (!request_id.empty())
        return request_id;
    return "task-request-" + std::to_string(next_id_);
}

std::string TaskManager::error_json(
    const std::string& operation,
    const std::string& error_code,
    const std::string& error,
    bool retryable) const
{
    return "{\"ok\":false,\"status\":\"failed\",\"operation\":\"" +
        ServiceUtils::escape_json(operation) + "\",\"error_code\":\"" +
        ServiceUtils::escape_json(error_code) + "\",\"error\":\"" +
        ServiceUtils::escape_json(error) + "\",\"retryable\":" +
        (retryable ? "true" : "false") + "}";
}

std::string TaskManager::accepted_json_locked(const Task& task, bool duplicate) const
{
    return "{\"ok\":true,\"status\":\"accepted\",\"task_status\":\"" +
        std::string(state_name(task.state)) + "\",\"task_id\":\"" +
        ServiceUtils::escape_json(task.task_id) + "\",\"request_id\":\"" +
        ServiceUtils::escape_json(task.request_id) + "\",\"operation\":\"" +
        ServiceUtils::escape_json(task.operation) + "\",\"duplicate\":" +
        (duplicate ? "true" : "false") + "}";
}

std::string TaskManager::snapshot_json_locked(
    const Task& task,
    const std::string& query_operation) const
{
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    unsigned long long duration = 0;
    if (task.state == AsyncTaskState::Running)
        duration = elapsed_ms(task.started_at, now);
    else if (terminal(task.state) && task.started_at != std::chrono::steady_clock::time_point())
        duration = elapsed_ms(task.started_at, task.finished_at);

    std::string json = "{\"ok\":true,\"operation\":\"" +
        ServiceUtils::escape_json(query_operation) + "\",\"task_id\":\"" +
        ServiceUtils::escape_json(task.task_id) + "\",\"request_id\":\"" +
        ServiceUtils::escape_json(task.request_id) + "\",\"task_operation\":\"" +
        ServiceUtils::escape_json(task.operation) + "\",\"status\":\"" +
        state_name(task.state) + "\",\"progress\":" + std::to_string(task.progress) +
        ",\"duration_ms\":" + std::to_string(duration);
    if (!task.result.empty())
        json += ",\"result\":" + task.result;
    if (!task.internal_error.empty())
        json += ",\"error\":\"" + ServiceUtils::escape_json(task.internal_error) + "\"";
    return json + "}";
}

void TaskManager::prune_locked()
{
    while (tasks_.size() >= retained_capacity_ && !creation_order_.empty())
    {
        std::deque<std::string>::iterator oldest_terminal = creation_order_.end();
        for (std::deque<std::string>::iterator id = creation_order_.begin();
             id != creation_order_.end(); ++id)
        {
            const std::map<std::string, std::shared_ptr<Task> >::const_iterator candidate =
                tasks_.find(*id);
            if (candidate == tasks_.end() || terminal(candidate->second->state))
            {
                oldest_terminal = id;
                break;
            }
        }
        if (oldest_terminal == creation_order_.end())
            break;
        const std::string oldest = *oldest_terminal;
        std::map<std::string, std::shared_ptr<Task> >::iterator task = tasks_.find(oldest);
        if (task == tasks_.end())
        {
            creation_order_.erase(oldest_terminal);
            continue;
        }
        request_tasks_.erase(task->second->request_id);
        tasks_.erase(task);
        creation_order_.erase(oldest_terminal);
    }
}

std::string TaskManager::submit(
    const std::string& operation,
    const std::string& supplied_request_id,
    const std::string& signature,
    const TaskWork& work)
{
    if (operation.empty() || !work)
        return error_json("submit_task", "INVALID_ARGUMENT", "operation and work are required");
    if (!supplied_request_id.empty() && !valid_request_id(supplied_request_id))
        return error_json(operation, "INVALID_ARGUMENT", "request_id must be one token no longer than 128 characters");

    std::shared_ptr<Task> task = std::make_shared<Task>();
    bool duplicate = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_)
            return error_json(operation, "SERVICE_STOPPING", "task manager is stopping", true);

        const std::string request_id = normalize_request_id_locked(supplied_request_id);
        const std::map<std::string, std::string>::const_iterator existing_request =
            request_tasks_.find(request_id);
        if (existing_request != request_tasks_.end())
        {
            const std::map<std::string, std::shared_ptr<Task> >::const_iterator existing_task =
                tasks_.find(existing_request->second);
            if (existing_task == tasks_.end())
                return error_json(operation, "INTERNAL_ERROR", "request index is inconsistent", true);
            const std::shared_ptr<Task>& existing = existing_task->second;
            if (existing->operation != operation || existing->signature != signature)
                return error_json(operation, "CONFLICT", "request_id is already used by another task request");
            return accepted_json_locked(*existing, true);
        }

        // 立即移除已经取消但尚未被 worker 取走的占位，避免反复提交/取消使
        // std::queue 中积累无界的失效 shared_ptr。
        std::queue<std::shared_ptr<Task> > compacted_pending;
        while (!pending_.empty())
        {
            if (pending_.front()->state == AsyncTaskState::Queued)
                compacted_pending.push(pending_.front());
            pending_.pop();
        }
        pending_.swap(compacted_pending);
        prune_locked();
        if (pending_.size() >= queue_capacity_ || tasks_.size() >= retained_capacity_)
            return error_json(operation, "QUEUE_FULL", "task queue or result store is full", true);

        task->task_id = "task-" + std::to_string(next_id_++);
        task->request_id = request_id;
        task->operation = operation;
        task->signature = signature;
        task->work = work;
        task->created_at = std::chrono::steady_clock::now();
        tasks_[task->task_id] = task;
        request_tasks_[task->request_id] = task->task_id;
        creation_order_.push_back(task->task_id);
        pending_.push(task);
    }

    work_available_.notify_one();
    task_changed_.notify_all();
    log("task queued, task_id=" + task->task_id +
        ", request_id=" + task->request_id + ", operation=" + task->operation);
    std::lock_guard<std::mutex> lock(mutex_);
    return accepted_json_locked(*task, duplicate);
}

std::string TaskManager::status(const std::string& task_id) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const std::map<std::string, std::shared_ptr<Task> >::const_iterator task = tasks_.find(task_id);
    if (task == tasks_.end())
        return error_json("get_task_status", "NOT_FOUND", "task was not found");
    return snapshot_json_locked(*task->second, "get_task_status");
}

std::string TaskManager::list() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::ostringstream items;
    items << "[";
    std::size_t count = 0;
    for (std::deque<std::string>::const_iterator id = creation_order_.begin();
         id != creation_order_.end(); ++id)
    {
        const std::map<std::string, std::shared_ptr<Task> >::const_iterator task = tasks_.find(*id);
        if (task == tasks_.end())
            continue;
        if (count++ != 0)
            items << ",";
        items << snapshot_json_locked(*task->second, "task_snapshot");
    }
    items << "]";
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_tasks\",\"count\":"
             << count << ",\"tasks\":" << items.str() << "}";
    return response.str();
}

// 在任务锁内统计状态，保证同一份快照中的各数量彼此一致。
TaskMetrics TaskManager::metrics() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    TaskMetrics result;
    result.queue_capacity = queue_capacity_;
    result.retained_capacity = retained_capacity_;
    result.worker_count = workers_.size();
    result.retained = tasks_.size();
    for (const auto& item : tasks_)
    {
        switch (item.second->state)
        {
        case AsyncTaskState::Queued: ++result.queued; break;
        case AsyncTaskState::Running: ++result.running; break;
        case AsyncTaskState::Succeeded: ++result.succeeded; break;
        case AsyncTaskState::Failed: ++result.failed; break;
        case AsyncTaskState::Cancelled: ++result.cancelled; break;
        }
    }
    return result;
}

std::string TaskManager::wait(const std::string& task_id, unsigned long timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    const std::map<std::string, std::shared_ptr<Task> >::const_iterator found = tasks_.find(task_id);
    if (found == tasks_.end())
        return error_json("wait_task", "NOT_FOUND", "task was not found");
    const std::shared_ptr<Task> task = found->second;
    const bool finished = task_changed_.wait_for(
        lock,
        std::chrono::milliseconds(timeout_ms),
        [task]() { return TaskManager::terminal(task->state); });
    std::string response = snapshot_json_locked(*task, "wait_task");
    if (!finished)
        response.insert(response.size() - 1, ",\"wait_timed_out\":true");
    return response;
}

std::string TaskManager::cancel(const std::string& task_id)
{
    std::string response;
    bool cancelled_immediately = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::map<std::string, std::shared_ptr<Task> >::iterator found = tasks_.find(task_id);
        if (found == tasks_.end())
            return error_json("cancel_task", "NOT_FOUND", "task was not found");
        Task& task = *found->second;
        if (terminal(task.state))
            return error_json("cancel_task", "TASK_ALREADY_FINISHED", "task is already finished");
        task.cancel_requested = true;
        if (task.state == AsyncTaskState::Queued)
        {
            task.state = AsyncTaskState::Cancelled;
            task.progress = 0;
            task.finished_at = std::chrono::steady_clock::now();
            task.internal_error = "cancelled before execution";
            task.work = TaskWork();
            cancelled_immediately = true;
        }
        response = snapshot_json_locked(task, "cancel_task");
    }
    task_changed_.notify_all();
    log(std::string(cancelled_immediately ? "task cancelled" : "task cancellation requested") +
        ", task_id=" + task_id);
    return response;
}

// Worker 循环：取出队首任务、释放队列锁后执行，再写回最终状态。
void TaskManager::worker_loop()
{
    for (;;)
    {
        std::shared_ptr<Task> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            work_available_.wait(lock, [this]() { return stopping_ || !pending_.empty(); });
            if (stopping_ && pending_.empty())
                return;
            task = pending_.front();
            pending_.pop();
            if (task->state == AsyncTaskState::Cancelled)
                continue;
            task->state = AsyncTaskState::Running;
            task->started_at = std::chrono::steady_clock::now();
        }
        task_changed_.notify_all();
        log("task started, task_id=" + task->task_id +
            ", request_id=" + task->request_id + ", operation=" + task->operation);

        TaskContext context(
            [this, task]()
            {
                std::lock_guard<std::mutex> lock(mutex_);
                return stopping_ || task->cancel_requested;
            },
            [this, task](int progress)
            {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (task->state == AsyncTaskState::Running)
                        task->progress = progress;
                }
                task_changed_.notify_all();
            });

        std::string result;
        std::string exception_error;
        try
        {
            result = task->work(context);
        }
        catch (const std::exception& exception)
        {
            exception_error = exception.what();
        }
        catch (...)
        {
            exception_error = "unknown task exception";
        }

        AsyncTaskState final_state = AsyncTaskState::Failed;
        unsigned long long duration = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            task->finished_at = std::chrono::steady_clock::now();
            duration = elapsed_ms(task->started_at, task->finished_at);
            if (task->cancel_requested || stopping_)
            {
                task->state = AsyncTaskState::Cancelled;
                task->internal_error = "cancelled during execution";
            }
            else if (!exception_error.empty())
            {
                task->state = AsyncTaskState::Failed;
                task->internal_error = exception_error;
            }
            else
            {
                task->result = result;
                task->state = payload_succeeded(result)
                    ? AsyncTaskState::Succeeded
                    : AsyncTaskState::Failed;
                task->progress = 100;
            }
            final_state = task->state;
            // 任务完成后释放捕获的 IDL 等大对象，只保留最终结果。
            task->work = TaskWork();
        }
        task_changed_.notify_all();
        log("task " + std::string(state_name(final_state)) +
            ", task_id=" + task->task_id +
            ", request_id=" + task->request_id +
            ", operation=" + task->operation +
            ", duration_ms=" + std::to_string(duration));
    }
}

void TaskManager::shutdown()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_)
            return;
        stopping_ = true;
        for (std::map<std::string, std::shared_ptr<Task> >::iterator task = tasks_.begin();
             task != tasks_.end(); ++task)
        {
            if (terminal(task->second->state))
                continue;
            task->second->cancel_requested = true;
            if (task->second->state == AsyncTaskState::Queued)
            {
                task->second->state = AsyncTaskState::Cancelled;
                task->second->finished_at = std::chrono::steady_clock::now();
                task->second->internal_error = "cancelled during service shutdown";
                task->second->work = TaskWork();
            }
        }
    }
    work_available_.notify_all();
    task_changed_.notify_all();
    for (std::size_t index = 0; index < workers_.size(); ++index)
        if (workers_[index].joinable())
            workers_[index].join();
}
