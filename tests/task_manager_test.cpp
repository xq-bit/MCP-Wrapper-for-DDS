// TaskManager 单元测试 task_manager_test.cpp
/*
  职责：
  - 在不创建 DDS 实体的情况下验证任务提交、幂等和容量限制；
  - 验证排队、执行、完成、等待和取消状态迁移；
  - 验证 worker 线程关闭时能够安全回收。
*/
#include "../DDSService/task_manager.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main()
{
    TaskManager tasks(4, 16, NULL);
    std::atomic<int> execution_count(0);

    const std::string accepted = tasks.submit(
        "prepare_idl", "request-1", "same-input",
        [&execution_count](TaskContext& context)
        {
            ++execution_count;
            context.report_progress(50);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return std::string("{\"ok\":true,\"value\":7}");
        });
    if (accepted.find("\"task_id\":\"task-1\"") == std::string::npos)
        return 1;

    const std::string duplicate = tasks.submit(
        "prepare_idl", "request-1", "same-input",
        [](TaskContext&) { return std::string("{\"ok\":true}"); });
    if (duplicate.find("\"duplicate\":true") == std::string::npos)
        return 2;

    const std::string conflict = tasks.submit(
        "prepare_idl", "request-1", "different-input",
        [](TaskContext&) { return std::string("{\"ok\":true}"); });
    if (conflict.find("\"error_code\":\"CONFLICT\"") == std::string::npos)
        return 3;

    const std::string completed = tasks.wait("task-1", 2000);
    if (completed.find("\"status\":\"succeeded\"") == std::string::npos ||
        completed.find("\"result\":{\"ok\":true,\"value\":7}") == std::string::npos ||
        execution_count.load() != 1)
        return 4;

    const std::string failed = tasks.submit(
        "take_data", "request-2", "reader-1",
        [](TaskContext&) { return std::string("{\"ok\":false,\"error\":\"reader not found\"}"); });
    if (failed.find("\"task_id\":\"task-2\"") == std::string::npos)
        return 5;
    if (tasks.wait("task-2", 2000).find("\"status\":\"failed\"") == std::string::npos)
        return 6;

    const std::string blocker = tasks.submit(
        "wait", "request-3", "blocker",
        [](TaskContext& context)
        {
            for (int i = 0; i < 100 && !context.cancellation_requested(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return std::string("{\"ok\":true}");
        });
    const std::string queued = tasks.submit(
        "queued", "request-4", "queued",
        [](TaskContext&) { return std::string("{\"ok\":true}"); });
    if (blocker.empty() || queued.find("\"task_id\":\"task-4\"") == std::string::npos)
        return 7;
    if (tasks.cancel("task-4").find("\"status\":\"cancelled\"") == std::string::npos)
        return 8;
    tasks.cancel("task-3");
    tasks.shutdown();

    // 取消排队任务后应立即释放队列容量，失效占位不能无限积累。
    TaskManager bounded_tasks(1, 4, NULL);
    std::atomic<bool> blocker_started(false);
    bounded_tasks.submit(
        "blocker", "bounded-1", "blocker",
        [&blocker_started](TaskContext& context)
        {
            blocker_started = true;
            while (!context.cancellation_requested())
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return std::string("{\"ok\":false,\"error\":\"cancelled\"}");
        });
    while (!blocker_started.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const std::string bounded_queued = bounded_tasks.submit(
        "queued", "bounded-2", "first",
        [](TaskContext&) { return std::string("{\"ok\":true}"); });
    if (bounded_queued.find("\"status\":\"accepted\"") == std::string::npos)
        return 9;
    bounded_tasks.cancel("task-2");
    const std::string replacement = bounded_tasks.submit(
        "queued", "bounded-3", "replacement",
        [](TaskContext&) { return std::string("{\"ok\":true}"); });
    if (replacement.find("\"status\":\"accepted\"") == std::string::npos)
        return 10;
    bounded_tasks.cancel("task-1");
    bounded_tasks.shutdown();

    // 多 Worker 配置允许两个长等待任务同时运行，避免一个 Reader 阻塞另一个。
    TaskManager parallel_tasks(4, 8, NULL, 2);
    std::atomic<int> parallel_started(0);
    parallel_tasks.submit(
        "take_data", "parallel-1", "reader-1",
        [&parallel_started](TaskContext& context)
        {
            ++parallel_started;
            while (parallel_started.load() < 2 && !context.cancellation_requested())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return std::string("{\"ok\":true,\"reader_id\":1}");
        });
    parallel_tasks.submit(
        "take_data", "parallel-2", "reader-2",
        [&parallel_started](TaskContext& context)
        {
            ++parallel_started;
            while (parallel_started.load() < 2 && !context.cancellation_requested())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return std::string("{\"ok\":true,\"reader_id\":2}");
        });
    if (parallel_tasks.wait("task-1", 2000).find("\"status\":\"succeeded\"") == std::string::npos ||
        parallel_tasks.wait("task-2", 2000).find("\"status\":\"succeeded\"") == std::string::npos)
        return 11;
    parallel_tasks.shutdown();

    std::cout << "TaskManager tests passed\n";
    return 0;
}
