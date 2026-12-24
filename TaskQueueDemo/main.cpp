// 同步 DDSService 的任务队列概念验证 TaskQueueDemo/main.cpp
/*
  职责：
  - 使用一个后台 worker 演示任务提交、排队、进度、等待、取消和关闭；
  - 展示 mutex、condition_variable、shared_ptr 与 RAII 锁的基本配合方式；
  - 当前只执行按时长模拟的操作，不访问 MCP、网络或真实 DDS 实体；
  - 它是独立的教学样例；正式 DDSService 已使用 DDSService/task_manager.* 实现任务队列。
*/
#include <algorithm>
#include <chrono>
#include <condition_variable> // condition_variable 用于线程等待和通知
#include <ctime>
#include <iostream>
#include <map>
#include <memory>             // shared_ptr：自动管理任务对象生命周期
#include <mutex>              // mutex/lock_guard/unique_lock：保护共享数据
#include <queue>              // FIFO（先进先出）任务队列
#include <sstream>
#include <string>
#include <thread>             // worker 后台线程
#include <vector>

//任务状态枚举
/*
  - Queued：已经提交但还没有开始执行
  - Running：worker 正在执行
  - Succeeded：任务成功
  - Failed：任务执行失败
  - Cancelled：任务被取消
*/
enum class TaskState
{
	Queued,
	Running,
	Succeeded,
	Failed,
	Cancelled
};

//状态转字符串
static const char* task_state_name(TaskState state)
{
	switch (state)
	{
	case TaskState::Queued: return "queued";
	case TaskState::Running: return "running";
	case TaskState::Succeeded: return "succeeded";
	case TaskState::Failed: return "failed";
	case TaskState::Cancelled: return "cancelled";
	}
	return "unknown";
}

//判断任务是否已经结束
static bool is_terminal(TaskState state)
{
	return state == TaskState::Succeeded ||
		state == TaskState::Failed ||
		state == TaskState::Cancelled;
}

//日志
static std::mutex g_log_mutex;

static void log_message(const std::string& message)
{
	std::time_t now = std::time(NULL);
	std::tm local_time = {};
	localtime_s(&local_time, &now);
	char timestamp[32] = {};
	std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local_time);

	std::lock_guard<std::mutex> lock(g_log_mutex);
	std::cout << "\n[" << timestamp << "] " << message << std::endl;
}

//转义
static std::string escape_json(const std::string& value)
{
	std::string result;
	for (unsigned char ch : value)
	{
		switch (ch)
		{
		case '\\': result += "\\\\"; break;
		case '"': result += "\\\""; break;
		case '\b': result += "\\b"; break;
		case '\f': result += "\\f"; break;
		case '\n': result += "\\n"; break;
		case '\r': result += "\\r"; break;
		case '\t': result += "\\t"; break;
		default:
			if (ch >= 0x20)
			{
				result += static_cast<char>(ch);
			}
			break;
		}
	}
	return result;
}

// 任务快照：对外返回的只读副本，不直接暴露队列内部 Task。
struct TaskSnapshot
{
	std::string task_id;
	std::string request_id;
	std::string operation;
	TaskState state = TaskState::Queued;
	int progress = 0;
	int duration_ms = 0;
	std::string result;
	std::string error;
};

//任务状态响应
static std::string task_json(const TaskSnapshot& task)
{
	std::string json =
		"{\"ok\":true,\"task_id\":\"" + escape_json(task.task_id) +
		"\",\"request_id\":\"" + escape_json(task.request_id) +
		"\",\"operation\":\"" + escape_json(task.operation) +
		"\",\"status\":\"" + task_state_name(task.state) +
		"\",\"progress\":" + std::to_string(task.progress);

	if (!task.result.empty())
	{
		json += ",\"result\":\"" + escape_json(task.result) + "\"";
	}
	if (!task.error.empty())
	{
		json += ",\"error\":\"" + escape_json(task.error) + "\"";
	}
	return json + "}";
}

//任务受理响应
static std::string accepted_json(const TaskSnapshot& task)
{
	return
		"{\"ok\":true,\"status\":\"accepted\",\"task_status\":\"" +
		std::string(task_state_name(task.state)) +
		"\",\"task_id\":\"" + escape_json(task.task_id) +
		"\",\"request_id\":\"" + escape_json(task.request_id) +
		"\",\"operation\":\"" + escape_json(task.operation) + "\"}";
}

//错误响应
static std::string error_json(
	const std::string& error_code,
	const std::string& error,
	bool retryable)
{
	return "{\"ok\":false,\"status\":\"failed\",\"error_code\":\"" +
		escape_json(error_code) + "\",\"error\":\"" + escape_json(error) +
		"\",\"retryable\":" + (retryable ? "true" : "false") + "}";
}

// 任务队列：负责提交、查询、取消、等待和停止后台任务。
class TaskQueue
{
private:
    // Task 是内部可变对象；它的字段访问必须持有 mutex_。
	struct Task
	{
		std::string task_id;
		std::string request_id;
		std::string operation;
		TaskState state = TaskState::Queued;
		int progress = 0;
		int duration_ms = 0;
		bool cancel_requested = false;
		std::string result;
		std::string error;
	};


    const std::size_t queue_capacity_; // 只限制 pending_ 中尚未取出的任务数
    mutable std::mutex mutex_;         // 同一时刻只允许一个线程修改共享状态
    std::condition_variable work_available_; // 新任务到达时唤醒 worker
    std::condition_variable task_changed_;   // 状态变化时唤醒 wait 查询者
    // shared_ptr 允许 map、queue 和 worker 共同持有同一个 Task。
    std::queue<std::shared_ptr<Task> > pending_;
    std::map<std::string, std::shared_ptr<Task> > tasks_;
	unsigned long long next_id_ = 1;
	bool stopping_ = false;
	std::thread worker_;

	static TaskSnapshot snapshot_locked(const Task& task)
	{
		TaskSnapshot snapshot;
		snapshot.task_id = task.task_id;
		snapshot.request_id = task.request_id;
		snapshot.operation = task.operation;
		snapshot.state = task.state;
		snapshot.progress = task.progress;
		snapshot.duration_ms = task.duration_ms;
		snapshot.result = task.result;
		snapshot.error = task.error;
		return snapshot;
	}

    void worker_loop()
    {
		for (;;)
		{
			std::shared_ptr<Task> task;
			{
                // unique_lock 可在 wait 期间暂时解锁 mutex，让 submit/cancel 继续运行。
                std::unique_lock<std::mutex> lock(mutex_);
                work_available_.wait(
                    lock,
                    // 谓词防止虚假唤醒：只有真的停止或队列非空才继续。
                    [this]() { return stopping_ || !pending_.empty(); });

				if (stopping_ && pending_.empty())
				{
					return;
				}

                // 从队列取出 shared_ptr。即使 queue 删除该元素，局部 task
                // 仍会保持任务对象存活，直到本次执行结束。
                task = pending_.front();
				pending_.pop();
				if (task->state == TaskState::Cancelled)
				{
					continue;
				}
				task->state = TaskState::Running;
			}

            // queued -> running，通知所有正在查询任务状态的线程。
            task_changed_.notify_all();
			log_message(
				"task started, task_id=" + task->task_id +
				", operation=" + task->operation);

			bool cancelled = false;
			int elapsed_ms = 0;
			while (elapsed_ms < task->duration_ms)
			{
				const int step_ms = std::min(100, task->duration_ms - elapsed_ms);
				std::this_thread::sleep_for(std::chrono::milliseconds(step_ms));
				elapsed_ms += step_ms;

                {
                    // 只在修改状态的短临界区内持锁，sleep 不占用 mutex。
                    std::lock_guard<std::mutex> lock(mutex_);
					if (task->cancel_requested || stopping_)
					{
						task->state = TaskState::Cancelled;
						task->error = "cancelled during execution";
						cancelled = true;
					}
					else
					{
						task->progress = elapsed_ms * 100 / task->duration_ms;
					}
				}
				task_changed_.notify_all();
				if (cancelled)
				{
					break;
				}
			}

			if (cancelled)
			{
				log_message("task cancelled, task_id=" + task->task_id);
				continue;
			}

			TaskState final_state = TaskState::Succeeded;
			std::string final_message = task->operation + " completed";
			if (task->operation.find("fail:") == 0)
			{
				final_state = TaskState::Failed;
				final_message = "simulated operation failure";
			}

            {
                // 先写入完整的最终状态，再通知 wait()，避免读到半成品。
                std::lock_guard<std::mutex> lock(mutex_);
				task->progress = 100;
				task->state = final_state;
				if (final_state == TaskState::Succeeded)
				{
					task->result = final_message;
				}
				else
				{
					task->error = final_message;
				}
			}
			task_changed_.notify_all();
			log_message(
				std::string("task ") + task_state_name(final_state) +
				", task_id=" + task->task_id);
		}
	}
public:
    explicit TaskQueue(std::size_t queue_capacity)
        : queue_capacity_(queue_capacity), worker_(&TaskQueue::worker_loop, this)
    {
        // 构造时启动 worker；worker 没有任务时会阻塞等待。
	}

	~TaskQueue()
	{
		shutdown();
	}

	bool submit(
		const std::string& operation,
		int duration_ms,
		TaskSnapshot& accepted,
		std::string& error_code,
		std::string& error)
	{
		// 成功时 accepted 返回刚入队快照；失败原因分别写入 error_code/error。
		if (operation.empty())
		{
			error_code = "INVALID_ARGUMENT";
			error = "operation must not be empty";
			return false;
		}
		if (duration_ms < 100 || duration_ms > 60000)
		{
			error_code = "INVALID_ARGUMENT";
			error = "duration_ms must be between 100 and 60000";
			return false;
		}

        // make_shared 一次性分配控制块和 Task，比手动 new 更安全。
        std::shared_ptr<Task> task = std::make_shared<Task>();
        {
            // lock_guard 使用 RAII：进入作用域自动加锁，离开作用域自动解锁。
            // 检查容量、生成 ID、保存任务和入队必须是一个不可分割的步骤。
            std::lock_guard<std::mutex> lock(mutex_);
			if (stopping_)
			{
				error_code = "SERVICE_STOPPING";
				error = "task queue is stopping";
				return false;
			}
			if (pending_.size() >= queue_capacity_)
			{
				error_code = "QUEUE_FULL";
				error = "task queue is full";
				return false;
			}

			const unsigned long long sequence = next_id_++;
			task->task_id = "task-" + std::to_string(sequence);
			task->request_id = "request-" + std::to_string(sequence);
			task->operation = operation;
			task->duration_ms = duration_ms;
			tasks_[task->task_id] = task;
			pending_.push(task);
			accepted = snapshot_locked(*task);
		}

        // notify_one 只是唤醒一个等待中的 worker，不会代替 worker 执行任务。
        work_available_.notify_one();
        // 通知 wait()：任务已经从“未存在”变为 queued。
        task_changed_.notify_all();
		log_message(
			"task queued, task_id=" + accepted.task_id +
			", operation=" + operation);
		return true;
	}

    bool get(const std::string& task_id, TaskSnapshot& snapshot) const
    {
        // worker 可能同时修改 progress，因此读取也必须加锁。
        std::lock_guard<std::mutex> lock(mutex_);
		std::map<std::string, std::shared_ptr<Task> >::const_iterator it =
			tasks_.find(task_id);
		if (it == tasks_.end())
		{
			return false;
		}
		snapshot = snapshot_locked(*it->second);
		return true;
	}

	std::vector<TaskSnapshot> list() const
	{
		// 返回值是副本，调用方遍历时不需要继续持有队列 mutex。
		std::vector<TaskSnapshot> result;
		std::lock_guard<std::mutex> lock(mutex_);
		for (std::map<std::string, std::shared_ptr<Task> >::const_iterator it =
			tasks_.begin(); it != tasks_.end(); ++it)
		{
			result.push_back(snapshot_locked(*it->second));
		}
		return result;
	}

	bool cancel(
		const std::string& task_id,
		TaskSnapshot& snapshot,
		std::string& error)
	{
		// queued 任务立即变为 cancelled；running 任务由 worker 在下一检查点响应。
		{
			std::lock_guard<std::mutex> lock(mutex_);
			std::map<std::string, std::shared_ptr<Task> >::iterator it =
				tasks_.find(task_id);
			if (it == tasks_.end())
			{
				error = "task not found";
				return false;
			}

			Task& task = *it->second;
			if (is_terminal(task.state))
			{
				error = "task is already finished";
				snapshot = snapshot_locked(task);
				return false;
			}

			task.cancel_requested = true;
			if (task.state == TaskState::Queued)
			{
				task.state = TaskState::Cancelled;
				task.error = "cancelled before execution";
			}
			snapshot = snapshot_locked(task);
		}

		task_changed_.notify_all();
		log_message("task cancellation requested, task_id=" + task_id);
		return true;
	}

    bool wait(
		const std::string& task_id,
		int timeout_ms,
		TaskSnapshot& snapshot,
		std::string& error)
	{
        // wait_for 需要 unique_lock，因为等待时会自动释放 mutex，
        // 被通知后再重新加锁检查任务状态。
        std::unique_lock<std::mutex> lock(mutex_);
		std::map<std::string, std::shared_ptr<Task> >::iterator it =
			tasks_.find(task_id);
		if (it == tasks_.end())
		{
			error = "task not found";
			return false;
		}

		const std::shared_ptr<Task> task = it->second;
        // Lambda 是条件谓词；虚假唤醒时，如果条件仍为 false 会继续等待。
        const bool finished = task_changed_.wait_for(
			lock,
			std::chrono::milliseconds(timeout_ms),
			[task]() { return is_terminal(task->state); });
		snapshot = snapshot_locked(*task);
		if (!finished)
		{
			error = "wait timeout";
			return false;
		}
		return true;
	}

    void shutdown()
    {
        {
            // 先标记 stopping，再通知 worker；worker 在安全边界退出。
            std::lock_guard<std::mutex> lock(mutex_);
			if (stopping_)
			{
				return;
			}
			stopping_ = true;
			for (std::map<std::string, std::shared_ptr<Task> >::iterator it =
				tasks_.begin(); it != tasks_.end(); ++it)
			{
				Task& task = *it->second;
				if (!is_terminal(task.state))
				{
					task.cancel_requested = true;
					if (task.state == TaskState::Queued)
					{
						task.state = TaskState::Cancelled;
						task.error = "cancelled during shutdown";
					}
				}
			}
		}

        // notify_all 唤醒所有等待者。当前只有一个 worker，仍需让它检查停止标记。
        work_available_.notify_all();
		task_changed_.notify_all();
		if (worker_.joinable())
		{
			worker_.join();
		}
	}
};

static void print_help()
{
	// 命令行仅用于人工演示队列状态变化。
	std::cout
		<< "Commands:\n"
		<< "  submit <duration_ms> <operation>  Queue a simulated operation.\n"
		<< "  status <task_id>                Get one task snapshot.\n"
		<< "  list                            List all tasks.\n"
		<< "  wait <task_id> [timeout_ms]     Wait with a finite timeout.\n"
		<< "  cancel <task_id>                Request cancellation.\n"
		<< "  demo                            Submit three example tasks.\n"
		<< "  help                            Show this help.\n"
		<< "  exit                            Stop the queue and exit.\n"
		<< "\nUse an operation beginning with 'fail:' to simulate failure.\n";
}

static std::string trim_left(const std::string& value)
{
	const std::size_t first = value.find_first_not_of(" \t\r\n");
	return first == std::string::npos ? std::string() : value.substr(first);
}

static void submit_and_print(
	TaskQueue& queue,
	const std::string& operation,
	int duration_ms)
{
	TaskSnapshot accepted;
	std::string error_code;
	std::string error;
	if (!queue.submit(operation, duration_ms, accepted, error_code, error))
	{
		std::cout << error_json(error_code, error, error_code == "QUEUE_FULL")
			<< std::endl;
		return;
	}
	std::cout << accepted_json(accepted) << std::endl;
}

int main()
{
	// 一个 worker 保证示例执行顺序直观；容量 8 只限制尚未开始的 pending 任务。
	TaskQueue queue(8);
	std::cout << "TaskQueueDemo started with one worker and queue capacity 8.\n";
	print_help();

	std::string line;
	for (;;)
	{
		std::cout << "\ntask-queue> ";
		if (!std::getline(std::cin, line))
		{
			break;
		}

		std::istringstream input(line);
		std::string command;
		input >> command;

		if (command.empty())
		{
			continue;
		}
		if (command == "exit" || command == "quit")
		{
			break;
		}
		if (command == "help")
		{
			print_help();
			continue;
		}
		if (command == "demo")
		{
			submit_and_print(queue, "prepare_idl", 2000);
			submit_and_print(queue, "create_topic", 800);
			submit_and_print(queue, "fail:take_data", 1200);
			continue;
		}
		if (command == "submit")
		{
			int duration_ms = 0;
			input >> duration_ms;
			std::string operation;
			std::getline(input, operation);
			submit_and_print(queue, trim_left(operation), duration_ms);
			continue;
		}
		if (command == "status")
		{
			std::string task_id;
			input >> task_id;
			TaskSnapshot task;
			if (!queue.get(task_id, task))
			{
				std::cout << error_json("NOT_FOUND", "task not found", false)
					<< std::endl;
			}
			else
			{
				std::cout << task_json(task) << std::endl;
			}
			continue;
		}
		if (command == "list")
		{
			const std::vector<TaskSnapshot> tasks = queue.list();
			if (tasks.empty())
			{
				std::cout << "[]" << std::endl;
			}
			for (std::size_t i = 0; i < tasks.size(); ++i)
			{
				std::cout << task_json(tasks[i]) << std::endl;
			}
			continue;
		}
		if (command == "cancel")
		{
			std::string task_id;
			input >> task_id;
			TaskSnapshot task;
			std::string error;
			if (!queue.cancel(task_id, task, error))
			{
				const std::string error_code =
					error == "task not found" ?
					"NOT_FOUND" : "PRECONDITION_NOT_MET";
				std::cout << error_json(error_code, error, false)
					<< std::endl;
			}
			else
			{
				std::cout << task_json(task) << std::endl;
			}
			continue;
		}
		if (command == "wait")
		{
			std::string task_id;
			int timeout_ms = 5000;
			input >> task_id;
			if (!(input >> timeout_ms))
			{
				timeout_ms = 5000;
			}
			if (timeout_ms < 0 || timeout_ms > 60000)
			{
				std::cout << error_json(
					"INVALID_ARGUMENT",
					"timeout_ms must be between 0 and 60000",
					false) << std::endl;
				continue;
			}

			TaskSnapshot task;
			std::string error;
			if (!queue.wait(task_id, timeout_ms, task, error))
			{
				const bool timeout = error == "wait timeout";
				std::cout << error_json(
					timeout ? "TIMEOUT" : "NOT_FOUND",
					error,
					timeout) << std::endl;
				if (timeout)
				{
					std::cout << task_json(task) << std::endl;
				}
			}
			else
			{
				std::cout << task_json(task) << std::endl;
			}
			continue;
		}

		std::cout << error_json("UNKNOWN_COMMAND", "unknown command", false)
			<< std::endl;
	}

	std::cout << "Stopping task queue..." << std::endl;
	queue.shutdown();
	std::cout << "TaskQueueDemo stopped." << std::endl;
	return 0;
}
