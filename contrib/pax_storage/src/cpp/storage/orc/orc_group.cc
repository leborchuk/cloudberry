/*-------------------------------------------------------------------------
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 *
 * orc_group.cc
 *
 * IDENTIFICATION
 *	  contrib/pax_storage/src/cpp/storage/orc/orc_group.cc
 *
 *-------------------------------------------------------------------------
 */

#include "storage/orc/orc_group.h"

#include "comm/pax_memory.h"
#include "storage/toast/pax_toast.h"

namespace pax {

// Used in `ReadTuple`
// Different from the other `GetColumnDatum` function, in this function, if a
// null row is encountered, then we will perform an accumulation operation on
// `null_counts`. If no null row is encountered, the offset of the row data
// will be calculated through `null_counts`. The other `GetColumnDatum`
// function are less efficient in `foreach` because they have to calculate the
// offset of the row data from scratch every time.
//
// column is not owned
inline static std::pair<Datum, bool> GetColumnDatum(
    PaxColumn *column, const Bitmap8 *null_bitmap, size_t row_index,
    uint32 *null_counts) {
  Assert(column);
  Assert(row_index < column->GetRows());
  Datum rc;

  if (null_bitmap) {
    Assert(null_bitmap);
    if (!null_bitmap->Test(row_index)) {
      *null_counts += 1;
      return {0, true};
    }
    Assert(row_index >= *null_counts);
    rc = column->GetDatum(row_index - *null_counts);
  } else {
    Assert(*null_counts == 0);
    rc = column->GetDatum(row_index);
  }
  return {rc, false};
}

OrcGroup::OrcGroup(std::unique_ptr<PaxColumns> pax_column, size_t row_offset,
                   const std::vector<int> *proj_col_index,
                   std::shared_ptr<Bitmap8> micro_partition_visibility_bitmap)
    : pax_columns_(std::move(pax_column)),
      micro_partition_visibility_bitmap_(micro_partition_visibility_bitmap),
      row_offset_(row_offset),
      current_row_index_(0),
      proj_col_index_(proj_col_index),
      current_nulls_(pax_columns_->GetColumns(), 0),
      nulls_shuffle_(pax_columns_->GetColumns(), nullptr) {}

OrcGroup::~OrcGroup() {
  auto numb_of_column = pax_columns_->GetColumns();
  for (size_t i = 0; i < numb_of_column; i++) {
    if (nulls_shuffle_[i]) {
      PAX_DELETE_ARRAY(nulls_shuffle_[i]);
    }
  }
}

size_t OrcGroup::GetRows() const { return pax_columns_->GetRows(); }

size_t OrcGroup::GetRowOffset() const { return row_offset_; }

const std::unique_ptr<PaxColumns> &OrcGroup::GetAllColumns() const {
  return pax_columns_;
}

template <typename T>
static const void *BindFixedBuffer(PaxColumn *column) {
  if (column == nullptr || column->GetTypeLength() != sizeof(T)) return nullptr;
  auto typed = dynamic_cast<PaxCommColumn<T> *>(column);
  if (typed == nullptr) return nullptr;
  auto [buffer, bytes] = typed->GetBuffer();
  if (bytes != column->GetNonNullRows() * sizeof(T)) return nullptr;
  return buffer;
}

void OrcGroup::EnsureReadList(TupleTableSlot *slot) {
  if (read_list_desc_ == slot->tts_tupleDescriptor) return;
  read_list_desc_ = slot->tts_tupleDescriptor;
  read_columns_.clear();

  auto natts = slot->tts_tupleDescriptor->natts;
  auto column_nums = pax_columns_->GetColumns();
  if (proj_col_index_ && !proj_col_index_->empty()) {
    read_columns_.reserve(proj_col_index_->size());
    for (auto raw_index : *proj_col_index_) {
      size_t index = static_cast<size_t>(raw_index);
      if (index >= column_nums) {
        read_columns_.push_back(
            {ReadColumn::Action::kMissing, index, nullptr, nullptr, nullptr,
             ReadColumn::FixedType::kNone, nullptr});
      } else if (slot->tts_tupleDescriptor->attrs[index].attisdropped) {
        read_columns_.push_back(
            {ReadColumn::Action::kDropped, index, nullptr, nullptr, nullptr,
             ReadColumn::FixedType::kNone, nullptr});
      } else {
        auto column = (*pax_columns_)[index].get();
        auto type = slot->tts_tupleDescriptor->attrs[index].atttypid;
        const void *fixed_buffer = nullptr;
        auto fixed_type = ReadColumn::FixedType::kNone;
        if (!column->HasNull() && type == INT2OID) {
          fixed_buffer = BindFixedBuffer<int16>(column);
          if (fixed_buffer) fixed_type = ReadColumn::FixedType::kInt16;
        } else if (!column->HasNull() && type == INT4OID) {
          fixed_buffer = BindFixedBuffer<int32>(column);
          if (fixed_buffer) fixed_type = ReadColumn::FixedType::kInt32;
        }
        read_columns_.push_back(
            {ReadColumn::Action::kRead, index, column,
             column->HasNull() ? column->GetBitmap().get() : nullptr,
             &current_nulls_[index], fixed_type, fixed_buffer});
      }
    }
  } else {
    read_columns_.reserve(natts);
    for (size_t index = 0; index < static_cast<size_t>(natts); index++) {
      if (index >= column_nums) {
        read_columns_.push_back(
            {ReadColumn::Action::kMissing, index, nullptr, nullptr, nullptr,
             ReadColumn::FixedType::kNone, nullptr});
        break;
      } else if (!(*pax_columns_)[index]) {
        continue;
      } else if (slot->tts_tupleDescriptor->attrs[index].attisdropped) {
        read_columns_.push_back(
            {ReadColumn::Action::kDropped, index, nullptr, nullptr, nullptr,
             ReadColumn::FixedType::kNone, nullptr});
      } else {
        auto column = (*pax_columns_)[index].get();
        auto type = slot->tts_tupleDescriptor->attrs[index].atttypid;
        const void *fixed_buffer = nullptr;
        auto fixed_type = ReadColumn::FixedType::kNone;
        if (!column->HasNull() && type == INT2OID) {
          fixed_buffer = BindFixedBuffer<int16>(column);
          if (fixed_buffer) fixed_type = ReadColumn::FixedType::kInt16;
        } else if (!column->HasNull() && type == INT4OID) {
          fixed_buffer = BindFixedBuffer<int32>(column);
          if (fixed_buffer) fixed_type = ReadColumn::FixedType::kInt32;
        }
        read_columns_.push_back(
            {ReadColumn::Action::kRead, index, column,
             column->HasNull() ? column->GetBitmap().get() : nullptr,
             &current_nulls_[index], fixed_type, fixed_buffer});
      }
    }
  }
}

std::pair<bool, size_t> OrcGroup::ReadTuple(TupleTableSlot *slot) {
  int natts = 0;

  Assert(pax_columns_);

  auto &pax_columns = *pax_columns_;

  Assert(slot);

  // already consumed
  if (current_row_index_ >= pax_columns.GetRows()) {
    return {false, current_row_index_};
  }

  natts = slot->tts_tupleDescriptor->natts;

  if (micro_partition_visibility_bitmap_) {
    // skip invisible rows in micro partition
    while (current_row_index_ < pax_columns.GetRows() &&
           micro_partition_visibility_bitmap_->Test(row_offset_ +
                                                    current_row_index_)) {
      auto column_nums = pax_columns.GetColumns();
      for (size_t index = 0; index < column_nums; index++) {
        auto column = pax_columns[index].get();
        if (column && column->HasNull()) {
          const auto &bm = column->GetBitmap();
          Assert(bm);
          if (!bm->Test(current_row_index_)) {
            current_nulls_[index]++;
          }
        }
      }
      current_row_index_++;
    }

    if (current_row_index_ >= pax_columns.GetRows()) {
      return {false, current_row_index_};
    }
  }

  EnsureReadList(slot);
  if (read_columns_.size() == 1) {
    const auto &read_column = read_columns_.front();
    if (read_column.action == ReadColumn::Action::kRead &&
        read_column.fixed_type != ReadColumn::FixedType::kNone) {
      Assert(!read_column.null_bitmap);
      if (read_column.fixed_type == ReadColumn::FixedType::kInt16) {
        slot->tts_values[read_column.index] = Int16GetDatum(
            static_cast<const int16 *>(read_column.fixed_buffer)[current_row_index_]);
      } else {
        slot->tts_values[read_column.index] = Int32GetDatum(
            static_cast<const int32 *>(read_column.fixed_buffer)[current_row_index_]);
      }
      slot->tts_isnull[read_column.index] = false;
      return {true, current_row_index_++};
    }
  }

  const bool has_projection = proj_col_index_ && !proj_col_index_->empty();
  for (const auto &read_column : read_columns_) {
    if (read_column.null_bitmap) continue;
    switch (read_column.action) {
      case ReadColumn::Action::kMissing:
        cbdb::SlotGetMissingAttrs(
            slot, read_column.index,
            has_projection ? read_column.index + 1 : natts);
        break;
      case ReadColumn::Action::kDropped:
        slot->tts_isnull[read_column.index] = true;
        break;
      case ReadColumn::Action::kRead:
        Assert(read_column.column);
        std::tie(slot->tts_values[read_column.index],
                 slot->tts_isnull[read_column.index]) =
            GetColumnDatum(read_column.column, nullptr, current_row_index_,
                           read_column.null_counts);
        break;
    }
  }
  for (const auto &read_column : read_columns_) {
    if (!read_column.null_bitmap) continue;
    switch (read_column.action) {
      case ReadColumn::Action::kMissing:
        cbdb::SlotGetMissingAttrs(
            slot, read_column.index,
            has_projection ? read_column.index + 1 : natts);
        break;
      case ReadColumn::Action::kDropped:
        slot->tts_isnull[read_column.index] = true;
        break;
      case ReadColumn::Action::kRead:
        Assert(read_column.column);
        std::tie(slot->tts_values[read_column.index],
                 slot->tts_isnull[read_column.index]) =
            GetColumnDatum(read_column.column, read_column.null_bitmap,
                           current_row_index_, read_column.null_counts);
        break;
    }
  }
  return {true, current_row_index_++};
}

bool OrcGroup::GetTuple(TupleTableSlot *slot, size_t row_index) {
  size_t index = 0;
  size_t natts = 0;
  size_t column_nums = 0;

  Assert(pax_columns_);
  Assert(slot);

  if (row_index >= pax_columns_->GetRows()) {
    return false;
  }

  // if tuple has been deleted, return false;
  if (micro_partition_visibility_bitmap_ &&
      micro_partition_visibility_bitmap_->Test(row_offset_ + row_index)) {
    return false;
  }

  natts = static_cast<size_t>(slot->tts_tupleDescriptor->natts);
  column_nums = pax_columns_->GetColumns();

  for (index = 0; index < natts; index++) {
    // Same logic with `ReadTuple`
    if (index >= column_nums) {
      cbdb::SlotGetMissingAttrs(slot, index, natts);
      break;
    }

    auto column = ((*pax_columns_)[index]).get();

    if (!column) {
      continue;
    }

    if (unlikely(slot->tts_tupleDescriptor->attrs[index].attisdropped)) {
      slot->tts_isnull[index] = true;
      continue;
    }

    if (column->HasNull() && !nulls_shuffle_[index]) {
      CalcNullShuffle(column, index);
    }

    uint32 null_counts = 0;
    if (nulls_shuffle_[index]) {
      null_counts = nulls_shuffle_[index][row_index];
    }

    // different with `ReadTuple`
    std::tie(slot->tts_values[index], slot->tts_isnull[index]) =
        GetColumnDatum(column, column->GetBitmap().get(), row_index,
                       &null_counts);
  }

  return true;
}

std::pair<Datum, bool> OrcGroup::GetColumnValue(TupleDesc desc,
                                                size_t column_index,
                                                size_t row_index) {
  Assert(row_index < pax_columns_->GetRows());
  Assert(column_index < static_cast<size_t>(desc->natts));

  auto is_dropped = desc->attrs[column_index].attisdropped;
  if (is_dropped) {
    return {0, true};
  }

  if (column_index < pax_columns_->GetColumns()) {
    return GetColumnValueNoMissing(column_index, row_index);
  }

  AttrMissing *attrmiss = nullptr;
  if (desc->constr) attrmiss = desc->constr->missing;

  if (!attrmiss) {
    // no missing values array at all, so just fill everything in as NULL
    return {0, true};
  } else {
    // fill with default value
    return {attrmiss[column_index].am_value,
            !attrmiss[column_index].am_present};
  }
}

std::pair<Datum, bool> OrcGroup::GetColumnValueNoMissing(size_t column_index,
                                                         size_t row_index) {
  uint32 null_counts = 0;
  Assert(column_index < pax_columns_->GetColumns());
  auto column = (*pax_columns_)[column_index].get();

  // dropped column
  if (!column) {
    return {0, true};
  }

  if (column->HasNull()) {
    const auto &bm = column->GetBitmap();
    Assert(bm);
    if (!bm->Test(row_index)) {
      return {0, true};
    }

    // if not null value, calculate the null offsets array for each row
    if (!nulls_shuffle_[column_index]) {
      CalcNullShuffle(column, column_index);
    }
    null_counts = nulls_shuffle_[column_index][row_index];
  }
  return {column->GetDatum(row_index - null_counts), false};
}

void OrcGroup::CalcNullShuffle(PaxColumn *column, size_t column_index) {
  auto rows = column->GetRows();
  uint32 n_counts = 0;
  const auto &bm = column->GetBitmap();

  Assert(bm);
  Assert(column->HasNull() && !nulls_shuffle_[column_index]);

  nulls_shuffle_[column_index] = PAX_NEW_ARRAY<uint32>(rows);

  for (size_t i = 0; i < rows; i++) {
    if (!bm->Test(i)) {
      n_counts += 1;
    }
    nulls_shuffle_[column_index][i] = n_counts;
  }
}

}  // namespace pax
