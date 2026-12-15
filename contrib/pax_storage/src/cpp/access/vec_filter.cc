#include "access/vec_filter.h"

#ifdef IsPowerOf2
#undef IsPowerOf2
#endif
#include <arrow/util/bit_util.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

extern "C" {
#include "datatype/timestamp.h"
#include "utils/array.h"
#include "utils/lsyscache.h"
extern bool lc_collate_is_c(Oid collid);
}

namespace pax::vec {
namespace {

struct Value {
  uint64 bits = 0;
  std::string bytes;
  bool isnull = true;
  Oid type = InvalidOid;
  std::string_view view;
};

std::string_view Bytes(const Value &value) {
  return value.view.data() != nullptr ? value.view : std::string_view(value.bytes);
}

struct Mask {
  std::vector<uint8_t> value;
  std::vector<uint8_t> valid;
};

bool SupportedType(Oid type) {
  switch (type) {
    case BOOLOID:
    case CHAROID:
    case INT2OID:
    case INT4OID:
    case INT8OID:
    case FLOAT4OID:
    case FLOAT8OID:
    case DATEOID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
    case TEXTOID:
    case VARCHAROID:
      return true;
    default:
      return false;
  }
}

bool StringType(Oid type) {
  return type == TEXTOID || type == VARCHAROID || type == BPCHAROID;
}

bool IntegerType(Oid type) {
  return type == INT2OID || type == INT4OID || type == INT8OID;
}

int64 IntegerValue(const Value &value) {
  if (value.type == INT2OID) return static_cast<int16>(value.bits);
  if (value.type == INT4OID) return static_cast<int32>(value.bits);
  return static_cast<int64>(value.bits);
}

Var *DirectVar(Expr *expr) {
  while (expr != nullptr && IsA(expr, RelabelType))
    expr = reinterpret_cast<RelabelType *>(expr)->arg;
  return expr != nullptr && IsA(expr, Var) &&
                 reinterpret_cast<Var *>(expr)->varattno > 0
             ? reinterpret_cast<Var *>(expr)
             : nullptr;
}

Value FromDatum(Datum datum, bool isnull, Oid type) {
  Value value;
  value.isnull = isnull;
  value.type = type;
  if (isnull) return value;
  switch (type) {
    case BOOLOID:
      value.bits = DatumGetBool(datum);
      break;
    case CHAROID:
      value.bits = static_cast<uint8>(DatumGetChar(datum));
      break;
    case INT2OID:
      value.bits = static_cast<uint16>(DatumGetInt16(datum));
      break;
    case INT4OID:
      value.bits = static_cast<uint32>(DatumGetInt32(datum));
      break;
    case INT8OID:
      value.bits = static_cast<uint64>(DatumGetInt64(datum));
      break;
    case DATEOID: {
      int32 input = DatumGetInt32(datum);
      if (!DATE_NOT_FINITE(input))
        input += POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE;
      value.bits = static_cast<uint32>(input);
      break;
    }
    case TIMESTAMPOID:
    case TIMESTAMPTZOID: {
      int64 input = DatumGetInt64(datum);
      if (!TIMESTAMP_IS_NOBEGIN(input) && !TIMESTAMP_IS_NOEND(input))
        input += static_cast<int64>(POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) *
                 USECS_PER_DAY;
      value.bits = static_cast<uint64>(input);
      break;
    }
    case FLOAT4OID: {
      float input = DatumGetFloat4(datum);
      std::memcpy(&value.bits, &input, sizeof(input));
      break;
    }
    case FLOAT8OID: {
      double input = DatumGetFloat8(datum);
      std::memcpy(&value.bits, &input, sizeof(input));
      break;
    }
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      text *value_text = DatumGetTextPP(datum);
      value.bytes.assign(VARDATA_ANY(value_text), VARSIZE_ANY_EXHDR(value_text));
      break;
    }
    default:
      break;
  }
  return value;
}

Value ReadValueUntyped(const ArrowArray &array, Oid type, int64 row) {
  bool valid = array.null_count == 0 ||
               (array.null_count < 0 && array.buffers[0] == nullptr) ||
               (array.buffers[0] != nullptr &&
                arrow::bit_util::GetBit(
                   static_cast<const uint8_t *>(array.buffers[0]),
                   row + array.offset));
  if (!valid) return {};
  int64 adjusted = row + array.offset;
  switch (type) {
    case BOOLOID:
      return {arrow::bit_util::GetBit(
                  static_cast<const uint8_t *>(array.buffers[1]), adjusted),
              {}, false};
    case CHAROID:
      return {static_cast<uint8>(
                  static_cast<const int8 *>(array.buffers[1])[adjusted]),
              {}, false};
    case INT2OID:
      return {static_cast<uint16>(
                  static_cast<const int16 *>(array.buffers[1])[adjusted]),
              {}, false};
    case INT4OID:
    case DATEOID:
      return {static_cast<uint32>(
                  static_cast<const int32 *>(array.buffers[1])[adjusted]),
              {}, false};
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return {static_cast<uint64>(
                  static_cast<const int64 *>(array.buffers[1])[adjusted]),
              {}, false};
    case FLOAT4OID: {
      Value value;
      float input = static_cast<const float *>(array.buffers[1])[adjusted];
      std::memcpy(&value.bits, &input, sizeof(input));
      value.isnull = false;
      return value;
    }
    case FLOAT8OID: {
      Value value;
      double input = static_cast<const double *>(array.buffers[1])[adjusted];
      std::memcpy(&value.bits, &input, sizeof(input));
      value.isnull = false;
      return value;
    }
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      const int32 *offsets = static_cast<const int32 *>(array.buffers[1]);
      Value value;
      value.view = std::string_view(
          static_cast<const char *>(array.buffers[2]) + offsets[adjusted],
          offsets[adjusted + 1] - offsets[adjusted]);
      value.isnull = false;
      return value;
    }
    default:
      elog(ERROR, "unsupported vector filter type %u", type);
  }
}

Value ReadValue(const ArrowArray &array, Oid type, int64 row) {
  Value value = ReadValueUntyped(array, type, row);
  value.type = type;
  return value;
}

template <typename T>
int CompareFixed(T left, T right) {
  if constexpr (std::is_floating_point<T>::value) {
    bool left_nan = std::isnan(left);
    bool right_nan = std::isnan(right);
    if (left_nan || right_nan) {
      if (left_nan && right_nan) return 0;
      return left_nan ? 1 : -1;
    }
  }
  return left < right ? -1 : left > right ? 1 : 0;
}

template <typename T>
int CompareBits(uint64 left, uint64 right) {
  T l;
  T r;
  std::memcpy(&l, &left, sizeof(l));
  std::memcpy(&r, &right, sizeof(r));
  return CompareFixed(l, r);
}

int Compare(const Value &left, const Value &right, Oid type) {
  if (IntegerType(left.type) && IntegerType(right.type))
    return CompareFixed(IntegerValue(left), IntegerValue(right));
  switch (type) {
    case BOOLOID:
    case CHAROID:
      return CompareFixed(static_cast<uint8>(left.bits),
                          static_cast<uint8>(right.bits));
    case INT2OID:
      return CompareFixed(static_cast<int16>(left.bits),
                          static_cast<int16>(right.bits));
    case INT4OID:
    case DATEOID:
      return CompareFixed(static_cast<int32>(left.bits),
                          static_cast<int32>(right.bits));
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return CompareFixed(static_cast<int64>(left.bits),
                          static_cast<int64>(right.bits));
    case FLOAT4OID:
      return CompareBits<float>(left.bits, right.bits);
    case FLOAT8OID:
      return CompareBits<double>(left.bits, right.bits);
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      std::string_view left_bytes = Bytes(left);
      std::string_view right_bytes = Bytes(right);
      size_t common = std::min(left_bytes.size(), right_bytes.size());
      int result = common == 0 ? 0 : std::memcmp(left_bytes.data(),
                                                right_bytes.data(), common);
      if (result != 0) return result < 0 ? -1 : 1;
      return left_bytes.size() < right_bytes.size()
                 ? -1
                 : left_bytes.size() > right_bytes.size() ? 1 : 0;
    }
    default:
      elog(ERROR, "unsupported vector comparison type %u", type);
  }
}

enum class FilterNodeKind { kColumn, kCompare, kIn, kNull, kAnd, kOr, kNot };

struct FilterNode {
  FilterNodeKind kind;
  int child = -1;
  Oid type = InvalidOid;
  char operation = 0;
  bool negate = false;
  bool null_test_not = false;
  Value constant;
  std::vector<Value> values;
  std::vector<std::unique_ptr<FilterNode>> children;

  void Evaluate(const ArrowArray &batch, Mask &result) const {
    int64 rows = batch.length;
    result.value.assign(rows, 0);
    result.valid.assign(rows, 1);
    if (kind == FilterNodeKind::kAnd || kind == FilterNodeKind::kOr) {
      result.value.assign(rows, kind == FilterNodeKind::kOr ? 0 : 1);
      for (const auto &child_node : children) {
        Mask other;
        child_node->Evaluate(batch, other);
        for (int64 row = 0; row < rows; row++) {
          if (kind == FilterNodeKind::kAnd) {
            if ((result.valid[row] && result.value[row] == 0) ||
                (other.valid[row] && other.value[row] == 0)) {
              result.value[row] = 0;
              result.valid[row] = 1;
            } else if (result.valid[row] && other.valid[row]) {
              result.value[row] = 1;
              result.valid[row] = 1;
            } else {
              result.value[row] = 0;
              result.valid[row] = 0;
            }
          } else {
            if ((result.valid[row] && result.value[row]) ||
                (other.valid[row] && other.value[row])) {
              result.value[row] = 1;
              result.valid[row] = 1;
            } else if (result.valid[row] && other.valid[row]) {
              result.value[row] = 0;
              result.valid[row] = 1;
            } else {
              result.value[row] = 0;
              result.valid[row] = 0;
            }
          }
        }
      }
      return;
    }
    if (kind == FilterNodeKind::kNot) {
      children[0]->Evaluate(batch, result);
      for (int64 row = 0; row < rows; row++) result.value[row] ^= 1;
      return;
    }

    const ArrowArray &array = *batch.children[child];
    if (kind == FilterNodeKind::kNull) {
      for (int64 row = 0; row < rows; row++) {
        bool isnull = array.null_count > 0 && array.buffers[0] == nullptr;
        if (array.null_count != 0 && array.buffers[0] != nullptr)
          isnull = !arrow::bit_util::GetBit(
              static_cast<const uint8_t *>(array.buffers[0]), row + array.offset);
        result.value[row] = null_test_not ? !isnull : isnull;
      }
      return;
    }
    if (kind == FilterNodeKind::kColumn) {
      for (int64 row = 0; row < rows; row++) {
        Value value = ReadValue(array, type, row);
        result.valid[row] = !value.isnull;
        result.value[row] = !value.isnull && value.bits != 0;
      }
      return;
    }
    if (kind == FilterNodeKind::kIn) {
      for (int64 row = 0; row < rows; row++) {
        Value input = ReadValue(array, type, row);
        if (input.isnull) {
          result.valid[row] = 0;
          continue;
        }
        bool has_null = false;
        bool matched = false;
        for (const auto &candidate : values) {
          if (candidate.isnull)
            has_null = true;
          else if (Compare(input, candidate, type) == 0)
            matched = true;
        }
        result.value[row] = matched;
        result.valid[row] = matched || !has_null;
      }
      return;
    }
    for (int64 row = 0; row < rows; row++) {
      Value input = ReadValue(array, type, row);
      if (input.isnull || constant.isnull) {
        result.valid[row] = 0;
        continue;
      }
      bool value;
      if (operation == 's') {
        value = Bytes(input).find(Bytes(constant)) != std::string_view::npos;
      } else {
        int comparison = Compare(input, constant, type);
        switch (operation) {
          case '=': value = comparison == 0; break;
          case '!': value = comparison != 0; break;
          case '<': value = comparison < 0; break;
          case 'l': value = comparison <= 0; break;
          case '>': value = comparison > 0; break;
          case 'g': value = comparison >= 0; break;
          default: pg_unreachable();
        }
      }
      result.value[row] = negate ? !value : value;
    }
  }
};

int ChildColumn(Var *var, const std::vector<int> &projection) {
  if (projection.empty()) return var->varattno - 1;
  auto found = std::find(projection.begin(), projection.end(), var->varattno - 1);
  return found == projection.end() ? -1 : found - projection.begin();
}

std::unique_ptr<FilterNode> CompileExpr(
    Expr *expr, const std::vector<int> &projection,
    bool allow_deterministic_text_equality,
    bool allow_deterministic_text_like) {
  if (expr == nullptr) return nullptr;
  if (auto var = DirectVar(expr)) {
    if (var->vartype != BOOLOID) return nullptr;
    int child = ChildColumn(var, projection);
    if (child < 0) return nullptr;
    auto result = std::make_unique<FilterNode>();
    result->kind = FilterNodeKind::kColumn;
    result->type = BOOLOID;
    result->child = child;
    return result;
  }
  if (IsA(expr, NullTest)) {
    auto test = reinterpret_cast<NullTest *>(expr);
    auto var = DirectVar(test->arg);
    if (var == nullptr || test->argisrow || !SupportedType(var->vartype))
      return nullptr;
    int child = ChildColumn(var, projection);
    if (child < 0) return nullptr;
    auto result = std::make_unique<FilterNode>();
    result->kind = FilterNodeKind::kNull;
    result->null_test_not = test->nulltesttype == IS_NOT_NULL;
    result->child = child;
    return result;
  }
  if (IsA(expr, BoolExpr)) {
    auto boolean = reinterpret_cast<BoolExpr *>(expr);
    auto result = std::make_unique<FilterNode>();
    result->kind = boolean->boolop == AND_EXPR
                       ? FilterNodeKind::kAnd
                       : boolean->boolop == OR_EXPR ? FilterNodeKind::kOr
                                                    : FilterNodeKind::kNot;
    if (boolean->boolop == NOT_EXPR && list_length(boolean->args) != 1)
      return nullptr;
    ListCell *lc;
    foreach (lc, boolean->args) {
      auto child = CompileExpr(static_cast<Expr *>(lfirst(lc)), projection,
                               allow_deterministic_text_equality,
                               allow_deterministic_text_like);
      if (child == nullptr) return nullptr;
      result->children.emplace_back(std::move(child));
    }
    return result;
  }
  if (IsA(expr, ScalarArrayOpExpr)) {
    auto in = reinterpret_cast<ScalarArrayOpExpr *>(expr);
    if (!in->useOr || list_length(in->args) != 2 ||
        strcmp(get_opname(in->opno), "=") != 0)
      return nullptr;
    auto var = DirectVar(static_cast<Expr *>(linitial(in->args)));
    if (!IsA(lsecond(in->args), Const)) return nullptr;
    auto constant = reinterpret_cast<Const *>(lsecond(in->args));
    Oid element_type = get_element_type(constant->consttype);
    if (var == nullptr || !OidIsValid(element_type) ||
        !SupportedType(element_type) || !SupportedType(var->vartype) ||
        !(var->vartype == element_type ||
          (IntegerType(var->vartype) && IntegerType(element_type))))
      return nullptr;
    Oid collation = in->inputcollid == InvalidOid ? var->varcollid
                                                  : in->inputcollid;
    if (StringType(element_type) && !lc_collate_is_c(collation) &&
        !(allow_deterministic_text_equality &&
          get_collation_isdeterministic(collation)))
      return nullptr;
    int child = ChildColumn(var, projection);
    if (child < 0) return nullptr;
    auto result = std::make_unique<FilterNode>();
    result->kind = FilterNodeKind::kIn;
    result->type = var->vartype;
    result->child = child;
    if (constant->constisnull) {
      result->values.emplace_back();
      return result;
    }
    Datum *datums;
    bool *nulls;
    int count;
    deconstruct_array_builtin(DatumGetArrayTypeP(constant->constvalue),
                              element_type, &datums, &nulls, &count);
    for (int i = 0; i < count; i++)
      result->values.push_back(FromDatum(datums[i], nulls[i], element_type));
    return result;
  }
  if (!IsA(expr, OpExpr)) return nullptr;
  auto op = reinterpret_cast<OpExpr *>(expr);
  if (list_length(op->args) != 2) return nullptr;
  auto left = static_cast<Expr *>(linitial(op->args));
  auto right = static_cast<Expr *>(lsecond(op->args));
  auto var = DirectVar(left);
  auto constant_expr = IsA(right, Const) ? reinterpret_cast<Const *>(right)
                                         : nullptr;
  bool swap = false;
  if (var == nullptr) {
    var = DirectVar(right);
    constant_expr = IsA(left, Const) ? reinterpret_cast<Const *>(left) : nullptr;
    swap = true;
  }
  if (var == nullptr || constant_expr == nullptr || !SupportedType(var->vartype) ||
      !SupportedType(constant_expr->consttype) ||
      !(constant_expr->consttype == var->vartype ||
        (IntegerType(var->vartype) && IntegerType(constant_expr->consttype)))) {
    return nullptr;
  }
  Oid collation = op->inputcollid == InvalidOid ? var->varcollid : op->inputcollid;
  char *name = get_opname(op->opno);
  if (name == nullptr) return nullptr;
  bool equality = strcmp(name, "=") == 0 || strcmp(name, "<>") == 0;
  bool like = StringType(var->vartype) &&
              (strcmp(name, "~~") == 0 || strcmp(name, "!~~") == 0);
  bool deterministic_text_allowed =
      (equality && allow_deterministic_text_equality) ||
      (like && allow_deterministic_text_like);
  if (StringType(var->vartype) && !lc_collate_is_c(collation) &&
      !(deterministic_text_allowed && get_collation_isdeterministic(collation)))
    return nullptr;
  int child = ChildColumn(var, projection);
  if (child < 0) return nullptr;

  auto result = std::make_unique<FilterNode>();
  result->kind = FilterNodeKind::kCompare;
  result->type = var->vartype;
  result->child = child;
  result->constant = FromDatum(constant_expr->constvalue,
                               constant_expr->constisnull,
                               constant_expr->consttype);
  if (like) {
    if (constant_expr->constisnull) {
      result->operation = 's';
      result->constant.isnull = true;
      return result;
    }
    const std::string &pattern = result->constant.bytes;
    if (pattern.size() < 2 || pattern.front() != '%' || pattern.back() != '%' ||
        pattern.find_first_of("%_\\", 1) != pattern.size() - 1)
      return nullptr;
    result->operation = 's';
    result->constant.bytes = pattern.substr(1, pattern.size() - 2);
    result->negate = strcmp(name, "!~~") == 0;
    return result;
  }
  if (strcmp(name, "=") == 0)
    result->operation = '=';
  else if (strcmp(name, "<>") == 0)
    result->operation = '!';
  else if (strcmp(name, "<") == 0)
    result->operation = swap ? '>' : '<';
  else if (strcmp(name, "<=") == 0)
    result->operation = swap ? 'g' : 'l';
  else if (strcmp(name, ">") == 0)
    result->operation = swap ? '<' : '>';
  else if (strcmp(name, ">=") == 0)
    result->operation = swap ? 'l' : 'g';
  else
    return nullptr;
  return result;
}

class NativeFilter final : public Filter {
 public:
  explicit NativeFilter(std::unique_ptr<FilterNode> root) : root_(std::move(root)) {}

  void Evaluate(const ArrowArray &batch,
                std::vector<uint8_t> &selection) override {
    Mask mask;
    root_->Evaluate(batch, mask);
    selection.resize(batch.length);
    for (int64 row = 0; row < batch.length; row++)
      selection[row] = mask.valid[row] && mask.value[row];
  }

 private:
  std::unique_ptr<FilterNode> root_;
};

}  // namespace

std::unique_ptr<Filter> CompileFilter(
    List *quals, TupleDesc descriptor, const std::vector<int> &projection,
    bool allow_deterministic_text_equality,
    bool allow_deterministic_text_like) {
  (void)descriptor;
  if (quals == NIL) return nullptr;
  auto root = std::make_unique<FilterNode>();
  root->kind = FilterNodeKind::kAnd;
  ListCell *lc;
  foreach (lc, quals) {
    auto child = CompileExpr(static_cast<Expr *>(lfirst(lc)), projection,
                             allow_deterministic_text_equality,
                             allow_deterministic_text_like);
    if (child == nullptr) return nullptr;
    root->children.emplace_back(std::move(child));
  }
  return std::make_unique<NativeFilter>(std::move(root));
}

}  // namespace pax::vec
