#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "flow/qwen3vl/CloudVlmScheduler.h"
#include "media/VideoFrame.h"
#include "service/model/ICloudModelService.h"

namespace cosmo::service {

class CloudModelServiceImpl final : public ICloudModelService {
public:
    CloudModelServiceImpl() = default;
    ~CloudModelServiceImpl() override;

    void Init() override;

    std::vector<CloudProviderInfo> ListProviders() override;
    cosmo::util::ErrorEnum GetProvider(const std::string& id, CloudProviderInfo& info) override;
    cosmo::util::ErrorEnum SaveProvider(const CloudProviderInfo& info, bool& created) override;
    cosmo::util::ErrorEnum DeleteProvider(const std::string& id) override;
    CloudTestResult TestProvider(const std::string& id) override;
    CloudTestResult TestProviderConfig(const CloudProviderInfo& info) override;
    CloudTestResult ListProviderModels(const std::string& id) override;

    std::vector<CloudModelInfo> ListModels() override;
    cosmo::util::ErrorEnum GetModel(const std::string& code, CloudModelInfo& info) override;
    cosmo::util::ErrorEnum SaveModel(const CloudModelInfo& info, bool& created) override;
    cosmo::util::ErrorEnum DeleteModel(const std::string& code) override;
    CloudTestResult TestModel(const std::string& code) override;

    CloudInferResult Infer(const CloudInferRequest& request) override;

    std::vector<CloudPatrolTask> ListPatrolTasks() override;
    cosmo::util::ErrorEnum SavePatrolTask(CloudPatrolTask& info, bool& created) override;
    cosmo::util::ErrorEnum DeletePatrolTask(const std::string& id) override;
    CloudPatrolResult RunPatrolTask(const std::string& id, std::string* error = nullptr) override;
    std::vector<CloudPatrolResult> ListPatrolResults(const std::string& task_id, int limit) override;
    void AppendPatrolResult(const CloudPatrolResult& result) override;

    std::vector<CloudAnnotationProject> ListAnnotationProjects() override;
    cosmo::util::ErrorEnum SaveAnnotationProject(CloudAnnotationProject& info, bool& created) override;
    cosmo::util::ErrorEnum DeleteAnnotationProject(const std::string& id) override;
    CloudAnnotationSample CaptureAnnotation(const std::string& project_id,
                                            std::string* error = nullptr) override;
    std::vector<CloudAnnotationSample> ListAnnotationSamples(const std::string& project_id,
                                                            const std::string& status, int limit) override;
    CloudAnnotationSample AppendAnnotationSample(const CloudAnnotationSample& sample,
                                                 std::string* error = nullptr) override;
    cosmo::util::ErrorEnum ReviewAnnotationSample(const std::string& project_id,
                                                  const std::string& sample_id,
                                                  const std::string& status,
                                                  const std::string& note) override;
    nlohmann::json StudioOverview() override;

    bool ResolveRuntime(const std::string& code, CloudModelRuntime& runtime,
                        std::string* error = nullptr) override;
    bool IsCloudModel(const std::string& code) override;
    nlohmann::json Metrics() const override;
    void RecordMetric(bool success, int64_t latency_ms, int status_code, bool timed_out,
                      bool retry) override;

private:
    struct Paths {
        std::string root;
        std::string providers;
        std::string models;
        std::string key_file;
        std::string usage_file;
        std::string studio;
        std::string patrol;
        std::string patrol_results;
        std::string annotations;
    };

    Paths ResolvePaths() const;
    void EnsureInitialized();
    bool LoadSecretKey(std::string& key, std::string& error);
    std::string EncryptSecret(const std::string& plaintext) const;
    std::string DecryptSecret(const std::string& encoded) const;
    std::string MaskSecret(const std::string& plaintext) const;

    bool ReadProviderFile(const std::string& path, CloudProviderInfo& info, std::string& error) const;
    bool WriteProviderFile(const CloudProviderInfo& info, std::string& error);
    bool ReadModelFile(const std::string& path, CloudModelInfo& info, std::string& error) const;
    bool WriteModelFile(const CloudModelInfo& info, std::string& error);
    void BestEffortTouchProviderTest(CloudProviderInfo& info, const CloudTestResult& result);
    void BestEffortTouchModelTest(CloudModelInfo& info, const CloudTestResult& result);

    void StartWorker();
    void StopWorker();
    void WorkerLoop();
    void RunDueTasks();
    bool ReadPatrolTaskFile(const std::string& path, CloudPatrolTask& info) const;
    bool WritePatrolTaskFile(const CloudPatrolTask& info);
    bool ReadAnnotationProjectFile(const std::string& path, CloudAnnotationProject& info) const;
    bool WriteAnnotationProjectFile(const CloudAnnotationProject& info);
    std::string PatrolResultPath(const std::string& task_id) const;
    std::string AnnotationSamplePath(const std::string& project_id) const;
    nlohmann::json ReadJsonArrayBestEffort(const std::string& path) const;
    bool WriteJsonArrayBestEffort(const std::string& path, const nlohmann::json& array);
    void RefreshAnnotationCounts(CloudAnnotationProject& project,
                                 const nlohmann::json& samples) const;
    VideoFramePtr LoadInferFrame(const CloudInferRequest& request, std::string& error);
    CloudInferResult InferFrame(const CloudInferRequest& request, const VideoFramePtr& frame,
                                CloudVlmPriority priority = CloudVlmPriority::kInspection);

    CloudTestResult ProbeProvider(const CloudProviderInfo& info);
    CloudTestResult ProbeRemoteModel(const CloudProviderInfo& provider, const CloudModelInfo& model);
    std::vector<std::pair<std::string, std::string>> BuildHeaders(const CloudProviderInfo& info) const;
    std::string BuildUrl(const std::string& base_url, const std::string& path) const;
    std::string NormalizeBaseUrl(std::string value) const;
    std::string NormalizeEndpoint(std::string value) const;

    mutable std::mutex mutex_;
    std::atomic<bool> initialized_{false};
    std::string secret_key_;
    Paths paths_;

    mutable std::mutex metric_mutex_;
    uint64_t total_{0};
    uint64_t success_{0};
    uint64_t failed_{0};
    uint64_t timed_out_{0};
    uint64_t retried_{0};
    uint64_t throttled_{0};
    int64_t last_latency_ms_{0};
    std::deque<int64_t> recent_latencies_;

    std::thread worker_;
    std::condition_variable worker_cv_;
    std::mutex worker_mutex_;
    std::atomic<bool> worker_stop_{false};
    std::atomic<bool> worker_running_{false};
    std::atomic<bool> task_running_{false};
};

}  // namespace cosmo::service
