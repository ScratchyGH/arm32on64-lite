#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
namespace arm32 {
std::uint32_t crc32c(const void* data, std::size_t size, std::uint32_t crc = 0);
class BlockStore {
public:
struct Options {
std::string dir;
std::string name;
std::string key;
std::size_t most_bytes = 256 << 20;
int ages = 8;
std::size_t most_log_bytes = 64 << 20;
bool threads = true;
std::function<void(const BlockStore&)> quiet_report;
std::chrono::milliseconds quiet{10000};
};
enum class Found { Nothing, Blocks, OtherKey, Damaged, NoFolder };
explicit BlockStore(Options options);
~BlockStore();
BlockStore(const BlockStore&) = delete;
BlockStore& operator=(const BlockStore&) = delete;
std::span<const std::uint8_t> find(std::uint64_t location);
void keep(std::uint64_t location, std::vector<std::uint8_t>&& bytes);
void taken(std::uint64_t location);
void flush();
void merge(const std::string& done = "");
void went_quiet();
void merge_if_due();
Found found() const { return found_; }
std::size_t blocks_found() const { return blocks_found_; }
std::size_t bytes_found() const { return bytes_found_; }
std::uint64_t taken_count() const { return taken_count_.load(); }
std::uint64_t kept_count() const { return kept_count_.load(); }
std::uint64_t kept_bytes() const { return kept_bytes_.load(); }
std::uint64_t damaged_count() const { return damaged_.load(); }
std::uint64_t dropped_count() const { return dropped_.load(); }
std::uint64_t merge_count() const { return merges_.load(); }
std::uint64_t writer_wakes() const { return writer_wakes_.load(); }
std::size_t kept_table_bytes() const { return kept_table_bytes_.load(); }
struct Mapping {
const std::uint8_t* data = nullptr;
std::size_t size = 0;
};
struct Header;
struct IndexEntry;
private:
struct Record {
std::uint8_t type;
std::uint64_t location;
std::vector<std::uint8_t> bytes;
};
void open_blocks();
void open_logs();
bool merge_is_worth(std::size_t new_bytes, std::size_t logs) const;
void prune_used_logs();
void writer_loop();
std::uint64_t activity() const;
void wake_writer();
bool write_records(const std::deque<Record>& records, const std::vector<std::uint64_t>& used);
const Options options_;
Found found_ = Found::Nothing;
std::size_t blocks_found_ = 0, bytes_found_ = 0;
Mapping blocks_;
const IndexEntry* index_ = nullptr;
std::size_t index_count_ = 0;
std::size_t data_size_ = 0;
std::vector<Mapping> logs_;
struct Logged {
std::span<const std::uint8_t> bytes;
std::size_t bit;
};
std::unordered_map<std::uint64_t, Logged> logged_;
std::unique_ptr<std::atomic<std::uint64_t>[]> logged_used_;
std::unique_ptr<std::atomic<std::uint64_t>[]> used_;
std::vector<std::uint64_t> used_written_;
std::mutex write_lock_;
std::mutex lock_;
std::mutex due_lock_;
std::condition_variable wake_;
std::deque<Record> queue_;
std::size_t queued_bytes_ = 0;
std::vector<std::uint64_t> kept_slots_;
std::size_t kept_used_ = 0;
bool merge_wanted_ = false, stopping_ = false;
std::atomic<bool> asleep_{false};
bool woken_ = false;
std::size_t earlier_new_bytes_ = 0, earlier_block_logs_ = 0;
std::vector<std::string> used_only_logs_;
std::atomic<int> log_state_{-1};
std::string log_path_;
std::vector<std::string> own_logs_;
std::atomic<std::size_t> log_bytes_{0};
std::atomic<std::size_t> log_room_{0};
std::atomic<std::size_t> kept_table_bytes_{4096 * sizeof(std::uint64_t)};
std::atomic<std::size_t> unmerged_bytes_{0};
std::thread writer_;
std::atomic<std::uint64_t> taken_count_{0}, kept_count_{0}, kept_bytes_{0}, damaged_{0}, dropped_{0}, merges_{0}, writer_wakes_{0};
};
}
