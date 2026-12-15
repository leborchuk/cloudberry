#include "comm/cbdb_api.h"
#include "comm/bitmap.h"
#include "storage/filter/pax_filter.h"
#include "storage/local_file_system.h"
#include "storage/orc/porc.h"

#include <chrono>
#include <cinttypes>
#include <stdexcept>

extern "C" {
PG_MODULE_MAGIC;
PG_FUNCTION_INFO_V1(orc_replay);
// Keep PostgreSQL from finding pax.so's initializer through this module.
void _PG_init() {}
}

namespace {

using Clock = std::chrono::steady_clock;

struct ReplayResult {
  uint64_t rows = 0;
  uint64_t digest = 14695981039346656037ULL;
  uint64_t groups = 0;
  uint64_t scan_ns = 0;

  void mix(uint64_t value) {
    digest = (digest ^ value) * 1099511628211ULL;
  }
};

bool hidden(size_t row, size_t rows, int delete_mode) {
  if (delete_mode == 1) return row % 31 < 4 || row + 8 >= rows;
  if (delete_mode == 2) return (row >= 31 && row < 8000) || row + 8 >= rows;
  if (delete_mode == 3) return true;
  return false;
}

ReplayResult replay(const char *path, int natts, int user_index, bool wide,
                    int delete_mode, int repeats) {
  using namespace pax;
  auto *fs = Singleton<LocalFileSystem>::GetInstance();
  OrcReader reader(fs->Open(path, fs::kReadMode));

  auto filter = std::make_shared<PaxFilter>();
  std::vector<bool> projection(natts, false);
  projection[natts == 105 ? 1 : 0] = true;
  projection[user_index] = wide;
  filter->SetColumnProjection(std::move(projection));
  MicroPartitionReader::ReaderOptions options;
  options.filter = filter;
  reader.Open(options);

  auto desc = CreateTemplateTupleDesc(natts);
  const int java_index = natts == 105 ? 1 : 0;
  for (int i = 0; i < natts; ++i) {
    Oid type = i == java_index ? INT2OID : i == user_index ? INT8OID : INT4OID;
    TupleDescInitEntry(desc, i + 1, nullptr, type, -1, 0);
  }
  auto *slot = MakeSingleTupleTableSlot(desc, &TTSOpsVirtual);

  ReplayResult result;
  result.groups = reader.GetGroupNums();
  size_t physical_rows = 0;
  for (size_t i = 0; i < result.groups; ++i)
    physical_rows += reader.GetTupleCountsInGroup(i);

  std::shared_ptr<Bitmap8> visibility;
  if (delete_mode != 0) {
    visibility = std::make_shared<Bitmap8>(physical_rows);
    for (size_t row = 0; row < physical_rows; ++row)
      if (hidden(row, physical_rows, delete_mode)) visibility->Set(row);
  }

  for (int pass = 0; pass <= repeats; ++pass) {
    uint64_t rows = 0;
    for (size_t i = 0; i < result.groups; ++i) {
      auto group = reader.ReadGroup(i);
      if (visibility) group->SetVisibilityMap(visibility);

      if (pass == 0) {
        while (true) {
          auto [ok, offset] = group->ReadTuple(slot);
          if (!ok) break;
          result.mix(group->GetRowOffset() + offset);
          result.mix(slot->tts_isnull[java_index]);
          if (!slot->tts_isnull[java_index])
            result.mix(DatumGetInt16(slot->tts_values[java_index]));
          if (wide) {
            result.mix(slot->tts_isnull[user_index]);
            if (!slot->tts_isnull[user_index])
              result.mix(DatumGetInt64(slot->tts_values[user_index]));
          }
          ++rows;
        }
      } else {
        const auto start = Clock::now();
        while (group->ReadTuple(slot).first) ++rows;
        result.scan_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
                              Clock::now() - start).count();
      }
    }
    if (pass == 0)
      result.rows = rows;
    else if (rows != result.rows)
      throw std::runtime_error("row count changed between passes");
  }

  ExecDropSingleTupleTableSlot(slot);
  reader.Close();
  return result;
}

}  // namespace

extern "C" Datum orc_replay(PG_FUNCTION_ARGS) {
  const char *path = text_to_cstring(PG_GETARG_TEXT_PP(0));
  const int natts = PG_GETARG_INT32(1);
  const int user_index = PG_GETARG_INT32(2);
  const bool wide = PG_GETARG_BOOL(3);
  const int delete_mode = PG_GETARG_INT32(4);
  const int repeats = PG_GETARG_INT32(5);
  if (!((natts == 105 && user_index == 9) ||
        (natts == 3 && user_index == 1)) ||
      delete_mode < 0 || delete_mode > 3 || repeats < 0 || repeats > 10000)
    ereport(ERROR, (errmsg("invalid replay layout, delete mode, or repeat count")));

  ReplayResult result;
  try {
    result = replay(path, natts, user_index, wide, delete_mode, repeats);
  } catch (...) {
    ereport(ERROR, (errmsg("could not replay the PAX fixture")));
  }

  PG_RETURN_TEXT_P(cstring_to_text(psprintf(
      "%" PRIu64 " %016" PRIx64 " %" PRIu64 " %" PRIu64,
      result.rows, result.digest, result.groups, result.scan_ns)));
}
