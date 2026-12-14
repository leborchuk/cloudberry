#include "format/vec_kernel.h"

#ifdef IsPowerOf2
#undef IsPowerOf2
#endif
#include <arrow/util/bit_util.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

extern "C" {
#include "common/int.h"
#include "utils/date.h"
#include "datatype/timestamp.h"
#include "executor/nodeAgg.h"
#include "mb/pg_wchar.h"
#include "storage/buffile.h"
#include "utils/array.h"
#include "utils/builtins.h"
#include "utils/float.h"
#include "utils/fmgrprotos.h"
#include "utils/timestamp.h"
}

namespace pax::vec {
namespace {

struct DistinctSet;

struct State {
  int64 count = 0;
  int64 sum = 0;
#ifdef HAVE_INT128
  int128 wide_sum = 0;
#endif
  double float_count = 0;
  double float_sum = 0;
  double float_sum_square = 0;
  float float4_sum = 0;
  uint64 value = 0;
  bool has_value = false;
  std::shared_ptr<DistinctSet> distinct;
};

struct Value {
  uint64 bits = 0;
  std::string bytes;
  bool isnull = true;

  bool operator==(const Value &other) const {
    return isnull == other.isnull && bits == other.bits && bytes == other.bytes;
  }
};

struct ValueHash {
  size_t operator()(const Value &value) const {
    size_t hash = 1469598103934665603UL;
    hash ^= value.isnull ? 0xff : 0;
    hash *= 1099511628211UL;
    for (size_t i = 0; i < sizeof(value.bits); i++) {
      hash ^= (value.bits >> (i * 8)) & 0xff;
      hash *= 1099511628211UL;
    }
    for (unsigned char byte : value.bytes) {
      hash ^= byte;
      hash *= 1099511628211UL;
    }
    return hash;
  }
};

struct DistinctSet {
  std::unordered_set<Value, ValueHash> values;
};

using Key = std::vector<Value>;

struct KeyHash {
  size_t operator()(const Key &key) const {
    size_t hash = 1469598103934665603UL;
    for (const auto &value : key) {
      hash ^= value.isnull ? 0xff : 0;
      hash *= 1099511628211UL;
      for (size_t i = 0; i < sizeof(value.bits); i++) {
        hash ^= (value.bits >> (i * 8)) & 0xff;
        hash *= 1099511628211UL;
      }
      for (unsigned char byte : value.bytes) {
        hash ^= byte;
        hash *= 1099511628211UL;
      }
    }
    return hash;
  }
};

struct Group {
  Key key;
  std::vector<State> states;
};

bool Selected(const std::vector<uint8_t> *selection, int64 row) {
  return selection == nullptr || (*selection)[row] != 0;
}

bool Valid(const ArrowArray &array, int64 row) {
  return array.null_count == 0 ||
         (array.null_count < 0 && array.buffers[0] == nullptr) ||
         (array.buffers[0] != nullptr &&
          arrow::bit_util::GetBit(
             static_cast<const uint8_t *>(array.buffers[0]),
             row + array.offset));
}

template <typename T>
T FixedValue(const ArrowArray &array, int64 row) {
  return static_cast<const T *>(array.buffers[1])[row + array.offset];
}

template <typename T>
uint64 NormalizedBits(T value) {
  if constexpr (std::is_floating_point<T>::value) {
    if (value == 0) value = 0;
    if (std::isnan(value)) {
      if constexpr (sizeof(T) == sizeof(float)) return UINT64CONST(0x7fc00000);
      return UINT64CONST(0x7ff8000000000000);
    }
  }
  uint64 bits = 0;
  std::memcpy(&bits, &value, sizeof(value));
  return bits;
}

Value ReadValue(const ArrowArray &array, Oid type, int64 row) {
  Value value;
  value.isnull = !Valid(array, row);
  if (value.isnull) return value;

  switch (type) {
    case BOOLOID:
      value.bits = arrow::bit_util::GetBit(
          static_cast<const uint8_t *>(array.buffers[1]), row + array.offset);
      break;
    case CHAROID:
      value.bits = static_cast<uint8>(FixedValue<int8>(array, row));
      break;
    case INT2OID:
      value.bits = static_cast<uint16>(FixedValue<int16>(array, row));
      break;
    case INT4OID:
      value.bits = static_cast<uint32>(FixedValue<int32>(array, row));
      break;
    case DATEOID: {
      int32 input = FixedValue<int32>(array, row);
      if (!DATE_NOT_FINITE(input))
        input -= POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE;
      value.bits = static_cast<uint32>(input);
      break;
    }
    case INT8OID:
      value.bits = static_cast<uint64>(FixedValue<int64>(array, row));
      break;
    case TIMESTAMPOID:
    case TIMESTAMPTZOID: {
      int64 input = FixedValue<int64>(array, row);
      if (!TIMESTAMP_IS_NOBEGIN(input) && !TIMESTAMP_IS_NOEND(input))
        input -= static_cast<int64>(POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) *
                 USECS_PER_DAY;
      value.bits = static_cast<uint64>(input);
      break;
    }
    case FLOAT4OID:
      value.bits = NormalizedBits(FixedValue<float>(array, row));
      break;
    case FLOAT8OID:
      value.bits = NormalizedBits(FixedValue<double>(array, row));
      break;
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      const int32 *offsets = static_cast<const int32 *>(array.buffers[1]);
      int64 adjusted = row + array.offset;
      int32 begin = offsets[adjusted];
      int32 end = offsets[adjusted + 1];
      value.bytes.assign(static_cast<const char *>(array.buffers[2]) + begin,
                         end - begin);
      break;
    }
    default:
      elog(ERROR, "unsupported vector group key type %u", type);
  }
  return value;
}

Value ReadExpressionValue(const ArrowArray &array, const ExpressionSpec &spec,
                          Oid source_type, int64 row) {
  Value input = ReadValue(array, source_type, row);
  if (spec.op == ExpressionOp::kDirect || input.isnull) return input;

  Value result;
  result.isnull = false;
  if (spec.op == ExpressionOp::kLength) {
    result.bits = static_cast<uint32>(pg_mbstrlen_with_len(
        input.bytes.data(), input.bytes.size()));
    return result;
  }

  Datum argument = PointerGetDatum(cstring_to_text(spec.argument.c_str()));
  if (spec.op == ExpressionOp::kDateTrunc) {
    Datum truncated = OidFunctionCall2Coll(
        spec.function, spec.collation, argument,
        Int64GetDatum(static_cast<int64>(input.bits)));
    result.bits = static_cast<uint64>(DatumGetInt64(truncated));
    pfree(DatumGetPointer(argument));
    return result;
  }

  if (spec.op != ExpressionOp::kRegexpReplace)
    elog(ERROR, "unsupported vector expression");
  Datum source = PointerGetDatum(
      cstring_to_text_with_len(input.bytes.data(), input.bytes.size()));
  Datum replacement = PointerGetDatum(cstring_to_text(spec.replacement.c_str()));
  Datum replaced;
  if (spec.has_flags) {
    Datum flags = PointerGetDatum(cstring_to_text(spec.flags.c_str()));
    replaced = OidFunctionCall4Coll(spec.function, spec.collation, source,
                                    argument, replacement, flags);
    pfree(DatumGetPointer(flags));
  } else {
    replaced = OidFunctionCall3Coll(spec.function, spec.collation, source,
                                    argument, replacement);
  }
  text *output = DatumGetTextPP(replaced);
  result.bytes.assign(VARDATA_ANY(output), VARSIZE_ANY_EXHDR(output));
  pfree(DatumGetPointer(replaced));
  pfree(DatumGetPointer(replacement));
  pfree(DatumGetPointer(source));
  pfree(DatumGetPointer(argument));
  return result;
}

Datum ValueDatum(const Value &value, const KeySpec &spec) {
  switch (spec.type) {
    case BOOLOID:
      return BoolGetDatum(value.bits != 0);
    case CHAROID:
      return CharGetDatum(static_cast<char>(value.bits));
    case INT2OID:
      return Int16GetDatum(static_cast<int16>(value.bits));
    case INT4OID:
    case DATEOID:
      return Int32GetDatum(static_cast<int32>(value.bits));
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return Int64GetDatum(static_cast<int64>(value.bits));
    case FLOAT4OID: {
      uint32 bits = static_cast<uint32>(value.bits);
      float result;
      std::memcpy(&result, &bits, sizeof(result));
      return Float4GetDatum(result);
    }
    case FLOAT8OID: {
      double result;
      std::memcpy(&result, &value.bits, sizeof(result));
      return Float8GetDatum(result);
    }
    case TEXTOID:
      return PointerGetDatum(cstring_to_text_with_len(value.bytes.data(),
                                                      value.bytes.size()));
    case VARCHAROID:
      return PointerGetDatum(varchar_input(value.bytes.data(), value.bytes.size(),
                                           spec.typmod, nullptr));
    case BPCHAROID:
      return PointerGetDatum(bpchar_input(value.bytes.data(), value.bytes.size(),
                                          spec.typmod, nullptr));
    default:
      elog(ERROR, "unsupported vector group key type %u", spec.type);
  }
}

template <typename T>
void SumFixed(State &state, const ArrowArray &array,
              const std::vector<uint8_t> *selection) {
  uint64 sum = static_cast<uint64>(state.sum);
  int64 count = state.count;
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row) || !Valid(array, row)) continue;
    sum += static_cast<uint64>(static_cast<int64>(FixedValue<T>(array, row)));
    count++;
  }
  state.sum = static_cast<int64>(sum);
  state.count = count;
}

#ifdef HAVE_INT128
template <typename T>
void WideSumFixed(State &state, const ArrowArray &array,
                  const std::vector<uint8_t> *selection) {
  int128 sum = state.wide_sum;
  int64 count = state.count;
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row) || !Valid(array, row)) continue;
    sum += static_cast<int128>(FixedValue<T>(array, row));
    count++;
  }
  state.wide_sum = sum;
  state.count = count;
}
#endif

template <typename T>
void AvgFloating(State &state, const ArrowArray &array,
                 const std::vector<uint8_t> *selection) {
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row) || !Valid(array, row)) continue;
    double input = static_cast<double>(FixedValue<T>(array, row));
    double old_count = state.float_count;
    double old_sum = state.float_sum;
    state.float_count += 1.0;
    state.float_sum += input;
    if (old_count > 0.0) {
      double tmp = input * state.float_count - state.float_sum;
      state.float_sum_square +=
          tmp * tmp / (state.float_count * old_count);
      if (std::isinf(state.float_sum) || std::isinf(state.float_sum_square)) {
        if (!std::isinf(old_sum) && !std::isinf(input)) float_overflow_error();
        state.float_sum_square = get_float8_nan();
      }
    } else if (std::isnan(input) || std::isinf(input)) {
      state.float_sum_square = get_float8_nan();
    }
    state.count++;
  }
}

template <typename T>
void SumFloating(State &state, const ArrowArray &array,
                 const std::vector<uint8_t> *selection) {
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row) || !Valid(array, row)) continue;
    if constexpr (sizeof(T) == sizeof(float)) {
      if (state.count == 0)
        state.float4_sum = FixedValue<T>(array, row);
      else
        state.float4_sum = float4_pl(state.float4_sum, FixedValue<T>(array, row));
    } else {
      if (state.count == 0)
        state.float_sum = FixedValue<T>(array, row);
      else
        state.float_sum = float8_pl(state.float_sum, FixedValue<T>(array, row));
    }
    state.count++;
  }
}

template <typename T>
bool Less(T left, T right) {
  if constexpr (std::is_floating_point<T>::value) {
    if (std::isnan(left)) return false;
    if (std::isnan(right)) return true;
  }
  return left < right;
}

template <typename T>
void MinMaxFixed(State &state, const ArrowArray &array,
                 const std::vector<uint8_t> *selection, bool maximum) {
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row) || !Valid(array, row)) continue;
    T input = FixedValue<T>(array, row);
    T current;
    uint64 bits = state.value;
    std::memcpy(&current, &bits, sizeof(current));
    bool replace = !state.has_value ||
                   (maximum ? Less(current, input) : Less(input, current));
    if (replace) {
      std::memcpy(&bits, &input, sizeof(input));
      state.value = bits;
      state.has_value = true;
    }
    state.count++;
  }
}

void AccumulateExpression(State &state, const AggregateSpec &spec,
                          const ArrowArray &array,
                          const std::vector<uint8_t> *selection);

void Accumulate(State &state, const AggregateSpec &spec,
                const ArrowArray &array,
                const std::vector<uint8_t> *selection) {
  if (spec.op == AggregateOp::kCountStar) {
    if (selection == nullptr)
      state.count += array.length;
    else
      state.count += std::count(selection->begin(), selection->end(), 1);
    return;
  }
  if (spec.expression.op != ExpressionOp::kDirect) {
    AccumulateExpression(state, spec, array, selection);
    return;
  }
  if (spec.op == AggregateOp::kCount) {
    if (selection == nullptr && array.null_count >= 0) {
      state.count += array.length - array.null_count;
      return;
    }
    for (int64 row = 0; row < array.length; row++)
      if (Selected(selection, row) && Valid(array, row)) state.count++;
    return;
  }
  if (spec.op == AggregateOp::kCountDistinct) {
    if (!state.distinct) state.distinct = std::make_shared<DistinctSet>();
    for (int64 row = 0; row < array.length; row++) {
      if (!Selected(selection, row) || !Valid(array, row)) continue;
      state.distinct->values.insert(ReadValue(array, spec.input_type, row));
    }
    state.count = state.distinct->values.size();
    return;
  }

  switch (spec.input_type) {
    case INT2OID:
      if (spec.op == AggregateOp::kAvg)
        SumFixed<int16>(state, array, selection);
      else if (spec.op == AggregateOp::kSum)
        SumFixed<int16>(state, array, selection);
      else
        MinMaxFixed<int16>(state, array, selection,
                           spec.op == AggregateOp::kMax);
      break;
    case INT4OID:
    case DATEOID:
      if (spec.op == AggregateOp::kAvg || spec.op == AggregateOp::kSum)
        SumFixed<int32>(state, array, selection);
      else
        MinMaxFixed<int32>(state, array, selection,
                           spec.op == AggregateOp::kMax);
      break;
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      if (spec.op == AggregateOp::kAvg || spec.op == AggregateOp::kSum) {
        if (spec.input_type == INT8OID) {
#ifdef HAVE_INT128
          WideSumFixed<int64>(state, array, selection);
#else
          elog(ERROR, "int8 vector aggregates require int128 support");
#endif
        } else {
          MinMaxFixed<int64>(state, array, selection,
                             spec.op == AggregateOp::kMax);
        }
      } else {
        MinMaxFixed<int64>(state, array, selection,
                           spec.op == AggregateOp::kMax);
      }
      break;
    case FLOAT4OID:
      if (spec.op == AggregateOp::kAvg)
        AvgFloating<float>(state, array, selection);
      else if (spec.op == AggregateOp::kSum)
        SumFloating<float>(state, array, selection);
      else
        MinMaxFixed<float>(state, array, selection,
                           spec.op == AggregateOp::kMax);
      break;
    case FLOAT8OID:
      if (spec.op == AggregateOp::kAvg)
        AvgFloating<double>(state, array, selection);
      else if (spec.op == AggregateOp::kSum)
        SumFloating<double>(state, array, selection);
      else
        MinMaxFixed<double>(state, array, selection,
                           spec.op == AggregateOp::kMax);
      break;
    default:
      elog(ERROR, "unsupported vector aggregate input type %u", spec.input_type);
  }
}

void AccumulateExpression(State &state, const AggregateSpec &spec,
                          const ArrowArray &array,
                          const std::vector<uint8_t> *selection) {
  for (int64 row = 0; row < array.length; row++) {
    if (!Selected(selection, row)) continue;
    Value value = ReadExpressionValue(array, spec.expression,
                                      spec.expression.source_type, row);
    if (value.isnull) continue;
    if (spec.op == AggregateOp::kCount) {
      state.count++;
      continue;
    }
    if (spec.op == AggregateOp::kCountDistinct) {
      if (!state.distinct) state.distinct = std::make_shared<DistinctSet>();
      state.distinct->values.insert(value);
      state.count = state.distinct->values.size();
      continue;
    }

    if (spec.input_type == DATEOID) {
      int32 input = static_cast<int32>(value.bits);
      if (!DATE_NOT_FINITE(input))
        input += POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE;
      value.bits = static_cast<uint32>(input);
    } else if (spec.input_type == TIMESTAMPOID ||
               spec.input_type == TIMESTAMPTZOID) {
      int64 input = static_cast<int64>(value.bits);
      if (!TIMESTAMP_IS_NOBEGIN(input) && !TIMESTAMP_IS_NOEND(input))
        input += static_cast<int64>(POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) *
                 USECS_PER_DAY;
      value.bits = static_cast<uint64>(input);
    }
    const void *buffers[] = {nullptr, &value.bits};
    ArrowArray one = {};
    one.length = 1;
    one.n_buffers = 2;
    one.buffers = buffers;
    AggregateSpec direct = spec;
    direct.expression = ExpressionSpec();
    Accumulate(state, direct, one, nullptr);
  }
}

Datum SerializeWide(const AggregateSpec &spec, const State &state) {
#ifdef HAVE_INT128
  struct Int128State {
    bool calc_sum_square;
    int64 count;
    int128 sum;
    int128 sum_square;
  } wide = {false, state.count, state.wide_sum, 0};

  auto aggregate_context =
      reinterpret_cast<AggState *>(newNode(sizeof(AggState), T_AggState));
  FmgrInfo flinfo;
  fmgr_info(spec.serial_function, &flinfo);
  FunctionCallInfo fcinfo = static_cast<FunctionCallInfo>(
      palloc0(sizeof(FunctionCallInfoBaseData) + sizeof(NullableDatum)));
  InitFunctionCallInfoData(*fcinfo, &flinfo, 1, InvalidOid,
                           reinterpret_cast<Node *>(aggregate_context), nullptr);
  fcinfo->args[0].value = PointerGetDatum(&wide);
  fcinfo->args[0].isnull = false;
  Datum result = FunctionCallInvoke(fcinfo);
  if (fcinfo->isnull) elog(ERROR, "aggregate serialization returned null");
  pfree(fcinfo);
  pfree(aggregate_context);
  return result;
#else
  (void)spec;
  (void)state;
  elog(ERROR, "int8 vector aggregates require int128 support");
#endif
}

Datum StateDatum(const AggregateSpec &spec, const State &state, bool *isnull) {
  *isnull = false;
  if (spec.op == AggregateOp::kCount || spec.op == AggregateOp::kCountStar ||
      spec.op == AggregateOp::kCountDistinct)
    return Int64GetDatum(state.count);

  if (spec.op == AggregateOp::kAvg) {
    if (spec.input_type == INT8OID) return SerializeWide(spec, state);
    if (spec.input_type == INT2OID || spec.input_type == INT4OID) {
      Datum values[2] = {Int64GetDatum(state.count), Int64GetDatum(state.sum)};
      return PointerGetDatum(construct_array(values, 2, INT8OID, sizeof(int64),
                                             true, TYPALIGN_DOUBLE));
    }
    Datum values[3] = {Float8GetDatum(state.float_count),
                       Float8GetDatum(state.float_sum),
                       Float8GetDatum(state.float_sum_square)};
    return PointerGetDatum(construct_array(values, 3, FLOAT8OID, sizeof(float8),
                                           FLOAT8PASSBYVAL, TYPALIGN_DOUBLE));
  }

  if (spec.input_type == INT8OID && spec.op == AggregateOp::kSum)
    return SerializeWide(spec, state);

  if (state.count == 0) {
    *isnull = true;
    return 0;
  }
  if (spec.op == AggregateOp::kSum) {
    if (spec.input_type == FLOAT4OID) return Float4GetDatum(state.float4_sum);
    if (spec.input_type == FLOAT8OID) return Float8GetDatum(state.float_sum);
    return Int64GetDatum(state.sum);
  }

  switch (spec.input_type) {
    case INT2OID: {
      int16 result = static_cast<int16>(state.value);
      return Int16GetDatum(result);
    }
    case INT4OID: {
      int32 result = static_cast<int32>(state.value);
      return Int32GetDatum(result);
    }
    case INT8OID:
      return Int64GetDatum(static_cast<int64>(state.value));
    case DATEOID: {
      int32 result = static_cast<int32>(state.value);
      if (!DATE_NOT_FINITE(result))
        result -= POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE;
      return Int32GetDatum(result);
    }
    case TIMESTAMPOID:
    case TIMESTAMPTZOID: {
      int64 result = static_cast<int64>(state.value);
      if (!TIMESTAMP_IS_NOBEGIN(result) && !TIMESTAMP_IS_NOEND(result))
        result -= static_cast<int64>(POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) *
                  USECS_PER_DAY;
      return Int64GetDatum(result);
    }
    case FLOAT4OID: {
      uint32 bits = static_cast<uint32>(state.value);
      float result;
      std::memcpy(&result, &bits, sizeof(result));
      return Float4GetDatum(result);
    }
    case FLOAT8OID: {
      double result;
      std::memcpy(&result, &state.value, sizeof(result));
      return Float8GetDatum(result);
    }
    default:
      elog(ERROR, "unsupported vector aggregate input type %u", spec.input_type);
  }
}

template <typename T>
void WritePod(BufFile *file, const T &value) {
  BufFileWrite(file, &value, sizeof(value));
}

template <typename T>
void ReadPod(BufFile *file, T &value) {
  BufFileReadExact(file, &value, sizeof(value));
}

void WriteState(BufFile *file, const State &state) {
  WritePod(file, state.count);
  WritePod(file, state.sum);
#ifdef HAVE_INT128
  WritePod(file, state.wide_sum);
#endif
  WritePod(file, state.float_count);
  WritePod(file, state.float_sum);
  WritePod(file, state.float_sum_square);
  WritePod(file, state.float4_sum);
  WritePod(file, state.value);
  WritePod(file, state.has_value);
}

void ReadState(BufFile *file, State &state) {
  ReadPod(file, state.count);
  ReadPod(file, state.sum);
#ifdef HAVE_INT128
  ReadPod(file, state.wide_sum);
#endif
  ReadPod(file, state.float_count);
  ReadPod(file, state.float_sum);
  ReadPod(file, state.float_sum_square);
  ReadPod(file, state.float4_sum);
  ReadPod(file, state.value);
  ReadPod(file, state.has_value);
}

bool StateValueLess(Oid type, uint64 left, uint64 right) {
  switch (type) {
    case INT2OID:
      return static_cast<int16>(left) < static_cast<int16>(right);
    case INT4OID:
    case DATEOID:
      return static_cast<int32>(left) < static_cast<int32>(right);
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return static_cast<int64>(left) < static_cast<int64>(right);
    case FLOAT4OID: {
      uint32 l = left;
      uint32 r = right;
      float left_value;
      float right_value;
      std::memcpy(&left_value, &l, sizeof(l));
      std::memcpy(&right_value, &r, sizeof(r));
      return Less(left_value, right_value);
    }
    case FLOAT8OID: {
      double left_value;
      double right_value;
      std::memcpy(&left_value, &left, sizeof(left));
      std::memcpy(&right_value, &right, sizeof(right));
      return Less(left_value, right_value);
    }
    default:
      elog(ERROR, "unsupported spilled min/max type %u", type);
  }
}

void MergeState(State &left, const State &right, const AggregateSpec &spec) {
  if (spec.op == AggregateOp::kCount || spec.op == AggregateOp::kCountStar) {
    left.count += right.count;
    return;
  }
  if (spec.op == AggregateOp::kCountDistinct) {
    if (right.distinct == nullptr) return;
    if (!left.distinct) left.distinct = std::make_shared<DistinctSet>();
    left.distinct->values.insert(right.distinct->values.begin(),
                                 right.distinct->values.end());
    left.count = left.distinct->values.size();
    return;
  }
  if (spec.op == AggregateOp::kMin || spec.op == AggregateOp::kMax) {
    if (!right.has_value) return;
    bool replace = !left.has_value ||
                   (spec.op == AggregateOp::kMax
                        ? StateValueLess(spec.input_type, left.value, right.value)
                        : StateValueLess(spec.input_type, right.value, left.value));
    if (replace) left.value = right.value;
    left.has_value = left.has_value || right.has_value;
    left.count += right.count;
    return;
  }
  if (spec.op == AggregateOp::kAvg &&
      (spec.input_type == FLOAT4OID || spec.input_type == FLOAT8OID)) {
    if (right.float_count == 0) return;
    if (left.float_count == 0) {
      left = right;
      return;
    }
    double count = left.float_count + right.float_count;
    double sum = float8_pl(left.float_sum, right.float_sum);
    double tmp = left.float_sum / left.float_count -
                 right.float_sum / right.float_count;
    double square = left.float_sum_square + right.float_sum_square +
                    left.float_count * right.float_count * tmp * tmp / count;
    if (std::isinf(square) && !std::isinf(left.float_sum_square) &&
        !std::isinf(right.float_sum_square))
      float_overflow_error();
    left.float_count = count;
    left.float_sum = sum;
    left.float_sum_square = square;
    left.count += right.count;
    return;
  }
  if (spec.op == AggregateOp::kSum && spec.input_type == FLOAT4OID) {
    if (right.count == 0) return;
    left.float4_sum = left.count == 0
                          ? right.float4_sum
                          : float4_pl(left.float4_sum, right.float4_sum);
  } else if (spec.op == AggregateOp::kSum && spec.input_type == FLOAT8OID) {
    if (right.count == 0) return;
    left.float_sum = left.count == 0
                         ? right.float_sum
                         : float8_pl(left.float_sum, right.float_sum);
  } else if (spec.input_type == INT8OID) {
#ifdef HAVE_INT128
    left.wide_sum += right.wide_sum;
#endif
  } else {
    left.sum = static_cast<int64>(static_cast<uint64>(left.sum) +
                                  static_cast<uint64>(right.sum));
  }
  left.count += right.count;
}

class NativeEngine final : public KernelEngine {
 public:
  NativeEngine(const std::vector<AggregateSpec> &aggregates,
               const std::vector<KeySpec> &keys, Size memory_budget)
      : aggregates_(aggregates), keys_(keys), memory_budget_(memory_budget) {
    if (keys_.empty()) {
      groups_.emplace_back();
      groups_[0].states.resize(aggregates_.size());
    }
  }

  void Push(const ArrowArray &batch, const ArrowSchema &schema,
            const std::vector<int> &child_columns,
            const std::vector<uint8_t> *selection) override {
    (void)schema;
    if (keys_.empty()) {
      for (size_t i = 0; i < aggregates_.size(); i++) {
        if (aggregates_[i].op == AggregateOp::kCountStar)
          Accumulate(groups_[0].states[i], aggregates_[i], batch, selection);
        else
          Accumulate(groups_[0].states[i], aggregates_[i],
                     *batch.children[child_columns[aggregates_[i].input_column]],
                     selection);
      }
      return;
    }

    for (int64 row = 0; row < batch.length; row++) {
      if (!Selected(selection, row)) continue;
      Key key;
      key.reserve(keys_.size());
      for (const auto &key_spec : keys_)
        key.emplace_back(ReadExpressionValue(
            *batch.children[child_columns[key_spec.input_column]],
            key_spec.expression,
            key_spec.expression.op == ExpressionOp::kDirect
                ? key_spec.type
                : key_spec.expression.source_type,
            row));
      auto found = lookup_.find(key);
      bool inserted = false;
      if (found == lookup_.end()) {
        Group group;
        group.key = std::move(key);
        group.states.resize(aggregates_.size());
        memory_used_ += sizeof(Group) + group.states.capacity() * sizeof(State);
        for (const auto &value : group.key)
          memory_used_ += sizeof(Value) + value.bytes.capacity();
        groups_.emplace_back(std::move(group));
        found = lookup_.emplace(groups_.back().key, groups_.size() - 1).first;
        memory_used_ += sizeof(Key) + sizeof(size_t) + sizeof(void *) * 2;
        inserted = true;
      }
      Group &group = groups_[found->second];
      for (size_t i = 0; i < aggregates_.size(); i++) {
        const auto &spec = aggregates_[i];
        if (spec.op == AggregateOp::kCountStar) {
          group.states[i].count++;
        } else {
          const ArrowArray &array =
              *batch.children[child_columns[spec.input_column]];
          if (!Valid(array, row)) continue;
          ArrowArray one = array;
          one.offset = array.offset + row;
          one.length = 1;
          Accumulate(group.states[i], spec, one, nullptr);
        }
      }
      if (inserted && memory_used_ > memory_budget_ && groups_.size() > 1)
        SpillAll();
    }
  }

  size_t Finish() override {
    if (keys_.empty()) return 1;
    if (spill_files_.empty()) return groups_.size();

    SpillAll();
    std::vector<Group> final_groups;
    for (BufFile *&file : spill_files_) {
      if (BufFileSeek(file, 0, 0, SEEK_SET) != 0)
        elog(ERROR, "could not seek vector aggregate spill file");
      Group group;
      while (ReadSpilledGroup(file, group)) {
        auto found = lookup_.find(group.key);
        if (found == lookup_.end()) {
          groups_.emplace_back(std::move(group));
          lookup_.emplace(groups_.back().key, groups_.size() - 1);
        } else {
          for (size_t i = 0; i < aggregates_.size(); i++)
            MergeState(groups_[found->second].states[i], group.states[i],
                       aggregates_[i]);
        }
      }
      final_groups.insert(final_groups.end(),
                          std::make_move_iterator(groups_.begin()),
                          std::make_move_iterator(groups_.end()));
      groups_.clear();
      lookup_.clear();
      BufFileClose(file);
      file = nullptr;
    }
    spill_files_.clear();
    groups_ = std::move(final_groups);
    return groups_.size();
  }

  void ReadGroup(size_t index, Datum *keys, bool *key_nulls, Datum *values,
                 bool *value_nulls) override {
    const Group &group = groups_[index];
    for (size_t i = 0; i < keys_.size(); i++) {
      key_nulls[i] = group.key[i].isnull;
      keys[i] = key_nulls[i] ? 0 : ValueDatum(group.key[i], keys_[i]);
    }
    for (size_t i = 0; i < aggregates_.size(); i++)
      values[i] = StateDatum(aggregates_[i], group.states[i], &value_nulls[i]);
  }

  ~NativeEngine() {
    for (BufFile *file : spill_files_)
      if (file != nullptr) BufFileClose(file);
  }

 private:
  void WriteSpilledGroup(BufFile *file, const Group &group) {
    uint32 count = group.key.size();
    WritePod(file, count);
    for (const auto &value : group.key) {
      WritePod(file, value.isnull);
      WritePod(file, value.bits);
      uint64 length = value.bytes.size();
      WritePod(file, length);
      if (length > 0) BufFileWrite(file, value.bytes.data(), length);
    }
    for (const auto &state : group.states) WriteState(file, state);
  }

  bool ReadSpilledGroup(BufFile *file, Group &group) {
    uint32 count;
    size_t read = BufFileReadMaybeEOF(file, &count, sizeof(count), true);
    if (read == 0) return false;
    if (read != sizeof(count) || count != keys_.size())
      elog(ERROR, "invalid vector aggregate spill record");
    group = Group();
    group.key.resize(count);
    for (auto &value : group.key) {
      ReadPod(file, value.isnull);
      ReadPod(file, value.bits);
      uint64 length;
      ReadPod(file, length);
      value.bytes.resize(length);
      if (length > 0) BufFileReadExact(file, value.bytes.data(), length);
    }
    group.states.resize(aggregates_.size());
    for (auto &state : group.states) ReadState(file, state);
    return true;
  }

  void SpillAll() {
    if (spill_files_.empty()) {
      spill_files_.reserve(16);
      for (int i = 0; i < 16; i++)
        spill_files_.push_back(BufFileCreateTemp(const_cast<char *>("VecHashAgg"), false));
    }
    KeyHash hash;
    for (const auto &group : groups_)
      WriteSpilledGroup(spill_files_[hash(group.key) % spill_files_.size()],
                        group);
    groups_.clear();
    lookup_.clear();
    memory_used_ = 0;
  }

  std::vector<AggregateSpec> aggregates_;
  std::vector<KeySpec> keys_;
  Size memory_budget_;
  Size memory_used_ = 0;
  std::vector<Group> groups_;
  std::unordered_map<Key, size_t, KeyHash> lookup_;
  std::vector<BufFile *> spill_files_;
};

}  // namespace

std::unique_ptr<KernelEngine> OpenNativeEngine(
    const std::vector<AggregateSpec> &aggregates,
    const std::vector<KeySpec> &keys, Size memory_budget) {
  return std::make_unique<NativeEngine>(aggregates, keys, memory_budget);
}

}  // namespace pax::vec
