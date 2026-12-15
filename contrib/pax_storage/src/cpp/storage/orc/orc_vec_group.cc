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
 * orc_vec_group.cc
 *
 * IDENTIFICATION
 *	  contrib/pax_storage/src/cpp/storage/orc/orc_vec_group.cc
 *
 *-------------------------------------------------------------------------
 */

#include "storage/orc/orc_group.h"
#include "storage/toast/pax_toast.h"
namespace pax {

inline static std::pair<Datum, bool> GetColumnDatum(PaxColumn *column,
                                                    size_t row_index) {
  if (column->HasNull()) {
    const auto &bm = column->GetBitmap();
    Assert(bm);
    if (!bm->Test(row_index)) {
      return {0, true};
    }
  }
  return {column->GetDatum(row_index), false};
}

OrcVecGroup::OrcVecGroup(std::unique_ptr<PaxColumns> &&pax_column,
                         size_t row_offset,
                         const std::vector<int> *proj_col_index)
    : OrcGroup(std::move(pax_column), row_offset, proj_col_index) {
  Assert(COLUMN_STORAGE_FORMAT_IS_VEC(pax_columns_));
}

std::pair<bool, size_t> OrcVecGroup::ReadTuple(TupleTableSlot *slot) {
  Assert(pax_columns_);
  Assert(slot);

  auto rows = pax_columns_->GetRows();
  if (current_row_index_ >= rows) {
    return {false, current_row_index_};
  }

  if (micro_partition_visibility_bitmap_) {
    while (current_row_index_ < rows &&
           micro_partition_visibility_bitmap_->Test(row_offset_ +
                                                    current_row_index_)) {
      current_row_index_++;
    }

    if (current_row_index_ >= rows) {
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
            static_cast<const int16 *>(
                read_column.fixed_buffer)[current_row_index_]);
      } else {
        slot->tts_values[read_column.index] = Int32GetDatum(
            static_cast<const int32 *>(
                read_column.fixed_buffer)[current_row_index_]);
      }
      slot->tts_isnull[read_column.index] = false;
      return {true, current_row_index_++};
    }
  }

  auto natts = slot->tts_tupleDescriptor->natts;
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
            GetColumnDatum(read_column.column, current_row_index_);
        break;
    }
  }
  for (const auto &read_column : read_columns_) {
    if (!read_column.null_bitmap) continue;
    Assert(read_column.action == ReadColumn::Action::kRead);
    Assert(read_column.column);
    std::tie(slot->tts_values[read_column.index],
             slot->tts_isnull[read_column.index]) =
        GetColumnDatum(read_column.column, current_row_index_);
  }
  return {true, current_row_index_++};
}

bool OrcVecGroup::GetTuple(TupleTableSlot *slot, size_t row_index) {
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

    // different with `ReadTuple`
    std::tie(slot->tts_values[index], slot->tts_isnull[index]) =
        GetColumnDatum(column, row_index);
  }

  return true;
}


std::pair<Datum, bool> OrcVecGroup::GetColumnValueNoMissing(size_t column_index,
                                                         size_t row_index) {
  Assert(column_index < pax_columns_->GetColumns());
  auto column = (*pax_columns_)[column_index].get();

  // dropped column
  if (!column) {
    return {0, true};
  }

  return GetColumnDatum(column, row_index);
}

}  // namespace pax
