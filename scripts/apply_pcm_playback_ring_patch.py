"""Replace burst-sensitive Gemini PCM task queues with a PSRAM playback ring."""
from pathlib import Path

def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    count = text.count(old)
    if count != 1:
        raise SystemExit(
            f"Expected exactly one PCM ring patch anchor in {path}: "
            f"{old[:100]!r}; found {count}"
        )
    path.write_text(text.replace(old, new, 1), encoding="utf-8")

def apply_pcm_playback_ring(upstream: Path) -> None:
    header = upstream / "main" / "audio" / "audio_service.h"
    source = upstream / "main" / "audio" / "audio_service.cc"

    replace_once(
        header,
        "#include <atomic>\n",
        "#include <atomic>\n#include <cstdint>\n",
    )
    replace_once(
        header,
        "    void EnablePcmBridge(bool enable);\n    void EnablePcmPlaybackMode(bool enable);\n",
        "    void EnablePcmBridge(bool enable);\n    bool EnablePcmPlaybackMode(bool enable);\n",
    )
    replace_once(
        header,
        "    bool PushPcmPlayback(std::vector<int16_t>&& pcm);\n"
        "    void ClearPcmPlayback();\n",
        "    bool PushPcmPlayback(const uint8_t* pcm_bytes, size_t bytes);\n"
        "    void CompletePcmPlaybackTurn();\n"
        "    void ClearPcmPlayback();\n",
    )
    replace_once(
        header,
        "    std::atomic<bool> pcm_bridge_enabled_{false};\n"
        "    std::atomic<bool> pcm_playback_mode_{false};\n",
        "    std::atomic<bool> pcm_bridge_enabled_{false};\n"
        "    std::atomic<bool> pcm_playback_mode_{false};\n"
        "    // 2 MiB PSRAM ring: about 43.7 seconds of mono 24 kHz PCM16.\n"
        "    static constexpr size_t kPcmPlaybackBufferBytes = 2 * 1024 * 1024;\n"
        "    int16_t* pcm_playback_buffer_ = nullptr;\n"
        "    size_t pcm_playback_capacity_samples_ = 0;\n"
        "    size_t pcm_playback_read_ = 0;\n"
        "    size_t pcm_playback_write_ = 0;\n"
        "    size_t pcm_playback_size_samples_ = 0;\n"
        "    bool pcm_playback_input_complete_ = true;\n"
        "    bool pcm_playback_drain_logged_ = false;\n"
        "    uint64_t pcm_playback_received_samples_ = 0;\n"
        "    uint64_t pcm_playback_played_samples_ = 0;\n"
        "    uint64_t pcm_playback_dropped_samples_ = 0;\n"
        "    size_t pcm_playback_peak_samples_ = 0;\n"
        "    uint32_t pcm_playback_underruns_ = 0;\n"
        "    uint32_t pcm_playback_producer_max_us_ = 0;\n"
        "    int64_t pcm_playback_started_us_ = 0;\n",
    )
    replace_once(
        source,
        "#include <esp_log.h>\n#include <cstring>\n",
        "#include <esp_log.h>\n#include <esp_heap_caps.h>\n#include <algorithm>\n#include <cstring>\n",
    )
    replace_once(
        source,
        "AudioService::~AudioService() {\n"
        "    if (event_group_ != nullptr) {\n",
        "AudioService::~AudioService() {\n"
        "    if (pcm_playback_buffer_ != nullptr) {\n"
        "        heap_caps_free(pcm_playback_buffer_);\n"
        "        pcm_playback_buffer_ = nullptr;\n"
        "    }\n"
        "    if (event_group_ != nullptr) {\n",
    )
    replace_once(
        source,
        "        pcm_bridge_enabled_.store(false);\n"
        "        pcm_playback_mode_.store(false);\n"
        "        audio_encode_queue_.clear();\n",
        "        pcm_bridge_enabled_.store(false);\n"
        "        pcm_playback_mode_.store(false);\n"
        "        pcm_playback_read_ = pcm_playback_write_ = pcm_playback_size_samples_ = 0;\n"
        "        pcm_playback_input_complete_ = true;\n"
        "        audio_encode_queue_.clear();\n",
    )

    replace_once(
        source,
        "void AudioService::EnablePcmPlaybackMode(bool enable) {\n"
        "    pcm_playback_mode_.store(enable);\n"
        "}\n",
        "bool AudioService::EnablePcmPlaybackMode(bool enable) {\n"
        "    if (enable && pcm_playback_buffer_ == nullptr) {\n"
        "        pcm_playback_buffer_ = static_cast<int16_t*>(\n"
        "            heap_caps_malloc(kPcmPlaybackBufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));\n"
        "        if (pcm_playback_buffer_ == nullptr) {\n"
        "            ESP_LOGE(TAG, \\"Could not allocate Gemini PCM playback ring in PSRAM\\");\n"
        "            return false;\n"
        "        }\n"
        "        pcm_playback_capacity_samples_ = kPcmPlaybackBufferBytes / sizeof(int16_t);\n"
        "        ESP_LOGI(TAG, \\"Gemini PCM ring allocated in PSRAM: %u bytes (%u ms)\\",\n"
        "                 static_cast<unsigned>(kPcmPlaybackBufferBytes),\n"
        "                 static_cast<unsigned>(pcm_playback_capacity_samples_ * 1000 / 24000));\n"
        "    }\n"
        "    std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "    pcm_playback_mode_.store(enable);\n"
        "    if (enable) {\n"
        "        pcm_playback_read_ = pcm_playback_write_ = pcm_playback_size_samples_ = 0;\n"
        "        pcm_playback_input_complete_ = true;\n"
        "        pcm_playback_drain_logged_ = false;\n"
        "        pcm_playback_received_samples_ = pcm_playback_played_samples_ = 0;\n"
        "        pcm_playback_dropped_samples_ = 0;\n"
        "        pcm_playback_peak_samples_ = 0;\n"
        "        pcm_playback_underruns_ = pcm_playback_producer_max_us_ = 0;\n"
        "        pcm_playback_started_us_ = 0;\n"
        "    } else {\n"
        "        pcm_playback_dropped_samples_ += pcm_playback_size_samples_;\n"
        "        pcm_playback_size_samples_ = 0;\n"
        "        pcm_playback_input_complete_ = true;\n"
        "    }\n"
        "    audio_queue_cv_.notify_all();\n"
        "    return true;\n"
        "}\n",
    )
    replace_once(
        source,
        "bool AudioService::PushPcmPlayback(std::vector<int16_t>&& pcm) {\n"
        "    if (pcm.empty() || service_stopped_.load()) {\n"
        "        return false;\n"
        "    }\n"
        "    std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "    if (audio_playback_queue_.full()) {\n"
        "        return false;  // Never silently discard already queued speech.\n"
        "    }\n"
        "    AudioTask task;\n"
        "    task.type = kAudioTaskTypeDecodeToPlaybackQueue;\n"
        "    task.pcm = std::move(pcm);\n"
        "    if (!audio_playback_queue_.push_back(std::move(task))) {\n"
        "        return false;\n"
        "    }\n"
        "    playback_drained_notified_ = false;\n"
        "    audio_queue_cv_.notify_all();\n"
        "    return true;\n"
        "}\n",
        "bool AudioService::PushPcmPlayback(const uint8_t* pcm_bytes, size_t bytes) {\n"
        "    if (pcm_bytes == nullptr || bytes == 0 || bytes % sizeof(int16_t) != 0 || service_stopped_.load() ||\n"
        "        pcm_playback_buffer_ == nullptr || !pcm_playback_mode_.load()) {\n"
        "        return false;\n"
        "    }\n"
        "    const size_t samples = bytes / sizeof(int16_t);\n"
        "    const int64_t started_us = esp_timer_get_time();\n"
        "    std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "    if (service_stopped_.load() || !pcm_playback_mode_.load()) {\n"
        "        return false;\n"
        "    }\n"
        "    if (samples > pcm_playback_capacity_samples_ - pcm_playback_size_samples_) {\n"
        "        pcm_playback_dropped_samples_ += samples;\n"
        "        return false;\n"
        "    }\n"
        "    if (pcm_playback_drain_logged_) {\n"
        "        pcm_playback_received_samples_ = pcm_playback_played_samples_ = 0;\n"
        "        pcm_playback_dropped_samples_ = 0;\n"
        "        pcm_playback_peak_samples_ = 0;\n"
        "        pcm_playback_underruns_ = 0;\n"
        "        pcm_playback_producer_max_us_ = 0;\n"
        "        pcm_playback_started_us_ = started_us;\n"
        "        pcm_playback_drain_logged_ = false;\n"
        "    }\n"
        "    if (pcm_playback_size_samples_ == 0 && pcm_playback_input_complete_) {\n"
        "        pcm_playback_started_us_ = started_us;\n"
        "    }\n"
        "    const size_t first = std::min(samples, pcm_playback_capacity_samples_ - pcm_playback_write_);\n"
        "    std::memcpy(pcm_playback_buffer_ + pcm_playback_write_, pcm_bytes, first * sizeof(int16_t));\n"
        "    if (samples > first) {\n"
        "        std::memcpy(pcm_playback_buffer_, pcm_bytes + first * sizeof(int16_t), (samples - first) * sizeof(int16_t));\n"
        "    }\n"
        "    pcm_playback_write_ = (pcm_playback_write_ + samples) % pcm_playback_capacity_samples_;\n"
        "    pcm_playback_size_samples_ += samples;\n"
        "    pcm_playback_received_samples_ += samples;\n"
        "    pcm_playback_peak_samples_ = std::max(pcm_playback_peak_samples_, pcm_playback_size_samples_);\n"
        "    pcm_playback_input_complete_ = false;\n"
        "    const uint32_t elapsed_us = static_cast<uint32_t>(esp_timer_get_time() - started_us);\n"
        "    pcm_playback_producer_max_us_ = std::max(pcm_playback_producer_max_us_, elapsed_us);\n"
        "    playback_drained_notified_ = false;\n"
        "    audio_queue_cv_.notify_all();\n"
        "    return true;\n"
        "}\n"
        "\nvoid AudioService::CompletePcmPlaybackTurn() {\n"
        "    bool notify_drained = false;\n"
        "    {\n"
        "        std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "        pcm_playback_input_complete_ = true;\n"
        "        notify_drained = MarkPlaybackDrainedLocked();\n"
        "        audio_queue_cv_.notify_all();\n"
        "    }\n"
        "    if (notify_drained && callbacks_.on_playback_drained) {\n"
        "        callbacks_.on_playback_drained();\n"
        "    }\n"
        "}\n",
    )
    replace_once(
        source,
        "void AudioService::ClearPcmPlayback() {\n"
        "    bool notify_drained = false;\n"
        "    {\n"
        "        std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "        audio_playback_queue_.clear();\n"
        "        notify_drained = MarkPlaybackDrainedLocked();\n"
        "        audio_queue_cv_.notify_all();\n"
        "    }\n"
        "    if (notify_drained && callbacks_.on_playback_drained) {\n"
        "        callbacks_.on_playback_drained();\n"
        "    }\n"
        "}\n",
        "void AudioService::ClearPcmPlayback() {\n"
        "    bool notify_drained = false;\n"
        "    {\n"
        "        std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "        audio_playback_queue_.clear();\n"
        "        pcm_playback_dropped_samples_ += pcm_playback_size_samples_;\n"
        "        pcm_playback_read_ = pcm_playback_write_ = pcm_playback_size_samples_ = 0;\n"
        "        pcm_playback_input_complete_ = true;\n"
        "        notify_drained = MarkPlaybackDrainedLocked();\n"
        "        audio_queue_cv_.notify_all();\n"
        "    }\n"
        "    if (notify_drained && callbacks_.on_playback_drained) {\n"
        "        callbacks_.on_playback_drained();\n"
        "    }\n"
        "}\n",
    )
    replace_once(
        source,
        "bool AudioService::IsPlaybackDrainedLocked() const {\n"
        "    return audio_decode_queue_.empty() && audio_playback_queue_.empty() && !decode_in_flight_ &&\n"
        "           !output_in_flight_;\n"
        "}\n",
        "bool AudioService::IsPlaybackDrainedLocked() const {\n"
        "    const bool pcm_drained = !pcm_playback_mode_.load() ||\n"
        "        (pcm_playback_size_samples_ == 0 && pcm_playback_input_complete_);\n"
        "    return audio_decode_queue_.empty() && audio_playback_queue_.empty() && !decode_in_flight_ &&\n"
        "           !output_in_flight_ && pcm_drained;\n"
        "}\n",
    )

    # Keep the original XiaoZhi Opus path intact, but let AudioOutputTask drain
    # full 60 ms PCM blocks directly from PSRAM at the codec's real playback rate.
    replace_once(
        source,
        "        audio_queue_cv_.wait(\n"
        "            lock, [this]() { return !audio_playback_queue_.empty() || service_stopped_.load(); });\n",
        "        audio_queue_cv_.wait(lock, [this]() {\n"
        "            const bool pcm_ready = pcm_playback_mode_.load() &&\n"
        "                (pcm_playback_size_samples_ >= 1440 ||\n"
        "                 (pcm_playback_input_complete_ && pcm_playback_size_samples_ > 0));\n"
        "            return !audio_playback_queue_.empty() || pcm_ready || service_stopped_.load();\n"
        "        });\n",
    )
    replace_once(
        source,
        "        if (service_stopped_.load()) {\n"
        "            break;\n"
        "        }\n\n"
        "        auto task = std::move(audio_playback_queue_.front());",
        "        if (service_stopped_.load()) {\n"
        "            break;\n"
        "        }\n\n"
        "        const bool pcm_ready = pcm_playback_mode_.load() &&\n"
        "            (pcm_playback_size_samples_ >= 1440 ||\n"
        "             (pcm_playback_input_complete_ && pcm_playback_size_samples_ > 0));\n"
        "        if (pcm_ready) {\n"
        "            const size_t samples = std::min<size_t>(1440, pcm_playback_size_samples_);\n"
        "            std::vector<int16_t> pcm(samples);\n"
        "            const size_t first = std::min(samples, pcm_playback_capacity_samples_ - pcm_playback_read_);\n"
        "            std::memcpy(pcm.data(), pcm_playback_buffer_ + pcm_playback_read_, first * sizeof(int16_t));\n"
        "            if (samples > first) {\n"
        "                std::memcpy(pcm.data() + first, pcm_playback_buffer_, (samples - first) * sizeof(int16_t));\n"
        "            }\n"
        "            pcm_playback_read_ = (pcm_playback_read_ + samples) % pcm_playback_capacity_samples_;\n"
        "            pcm_playback_size_samples_ -= samples;\n"
        "            output_in_flight_ = true;\n"
        "            audio_queue_cv_.notify_all();\n"
        "            lock.unlock();\n"
        "\n"
        "            if (!codec_->output_enabled()) {\n"
        "                esp_timer_stop(audio_power_timer_);\n"
        "                esp_timer_start_periodic(audio_power_timer_, AUDIO_POWER_CHECK_INTERVAL_MS * 1000);\n"
        "                codec_->EnableOutput(true);\n"
        "            }\n"
        "            codec_->OutputData(pcm);\n"
        "            last_output_time_ = std::chrono::steady_clock::now();\n"
        "            debug_statistics_.playback_count++;\n"
        "\n"
        "            bool notify_drained = false;\n"
        "            bool log_pcm_drained = false;\n"
        "            uint64_t rx_bytes = 0, played_bytes = 0, dropped_bytes = 0;\n"
        "            size_t peak_samples = 0;\n"
        "            uint32_t underruns = 0, producer_max_us = 0, playback_ms = 0;\n"
        "            lock.lock();\n"
        "            pcm_playback_played_samples_ += samples;\n"
        "            output_in_flight_ = false;\n"
        "            if (pcm_playback_size_samples_ == 0 && !pcm_playback_input_complete_) {\n"
        "                ++pcm_playback_underruns_;\n"
        "            }\n"
        "            if (pcm_playback_size_samples_ == 0 && pcm_playback_input_complete_ &&\n"
        "                !pcm_playback_drain_logged_) {\n"
        "                pcm_playback_drain_logged_ = true;\n"
        "                log_pcm_drained = true;\n"
        "                rx_bytes = pcm_playback_received_samples_ * sizeof(int16_t);\n"
        "                played_bytes = pcm_playback_played_samples_ * sizeof(int16_t);\n"
        "                dropped_bytes = pcm_playback_dropped_samples_ * sizeof(int16_t);\n"
        "                peak_samples = pcm_playback_peak_samples_;\n"
        "                underruns = pcm_playback_underruns_;\n"
        "                producer_max_us = pcm_playback_producer_max_us_;\n"
        "                playback_ms = pcm_playback_started_us_ > 0\n"
        "                    ? static_cast<uint32_t>((esp_timer_get_time() - pcm_playback_started_us_) / 1000)\n"
        "                    : 0;\n"
        "            }\n"
        "            notify_drained = MarkPlaybackDrainedLocked();\n"
        "            audio_queue_cv_.notify_all();\n"
        "            lock.unlock();\n"
        "            if (log_pcm_drained) {\n"
        "                ESP_LOGI(TAG, \"PCM_PLAYBACK_DRAINED rx_bytes=%llu played_bytes=%llu dropped_bytes=%llu peak_ms=%u underruns=%lu producer_max_us=%lu playback_ms=%u\",\n"
        "                         static_cast<unsigned long long>(rx_bytes),\n"
        "                         static_cast<unsigned long long>(played_bytes),\n"
        "                         static_cast<unsigned long long>(dropped_bytes),\n"
        "                         static_cast<unsigned>(peak_samples * 1000 / 24000),\n"
        "                         static_cast<unsigned long>(underruns),\n"
        "                         static_cast<unsigned long>(producer_max_us),\n"
        "                         static_cast<unsigned>(playback_ms));\n"
        "            }\n"
        "            if (notify_drained && callbacks_.on_playback_drained) {\n"
        "                callbacks_.on_playback_drained();\n"
        "            }\n"
        "            lock.lock();\n"
        "            continue;\n"
        "        }\n\n"
        "        auto task = std::move(audio_playback_queue_.front());",
    )
if __name__ == "__main__":
    from pathlib import Path
    apply_pcm_playback_ring(Path(__file__).resolve().parents[1] / "xiaozhi-src")
