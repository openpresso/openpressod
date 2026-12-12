#ifndef PAGINATION_HPP
#define PAGINATION_HPP

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

#include <openpresso_proto/sort_direction.pb.h>
#include <sqlite_orm/sqlite_orm.h>

namespace openpressod::db
{

template <typename Key>
struct PaginationCursor {
  int64_t id = 0;
  Key key{};
};

template <typename Key>
std::string encodeCursor(const PaginationCursor<Key>& cursor)
{
  std::ostringstream stream;
  stream.imbue(std::locale::classic());
  stream << cursor.id << ' ';
  if constexpr (std::is_same_v<Key, std::string>) {
    stream << std::quoted(cursor.key);
  }
  else {
    stream << cursor.key;
  }
  return stream.str();
}

template <typename Key>
PaginationCursor<Key> decodeCursor(std::string_view token)
{
  std::istringstream stream{std::string{token}};
  stream.imbue(std::locale::classic());
  PaginationCursor<Key> cursor;
  stream >> cursor.id;
  if constexpr (std::is_same_v<Key, std::string>) {
    stream >> std::quoted(cursor.key);
  }
  else {
    stream >> cursor.key;
  }

  if (stream.fail()) {
    throw std::invalid_argument{"Malformed pagination cursor"};
  }

  return cursor;
}

inline uint64_t pageSize(uint64_t requested)
{
  constexpr uint64_t maxPageSize = 100;
  return requested == 0 ? maxPageSize : std::min(requested, maxPageSize);
}

template <bool nameSort, typename Expression>
auto pageCollation(const Expression& expression)
{
  if constexpr (nameSort) {
    return expression.collate_nocase();
  }
  else {
    return expression;
  }
}

template <SortDirection direction, bool nameSort, typename Column, typename IdColumn, typename Key>
auto cursorCondition(const Column& column, IdColumn idColumn, const PaginationCursor<Key>& cursor)
{
  using sqlite_orm::c;
  // The leading bound gives SQLite an index range when the sort key is indexed.
  if constexpr (direction == SortDirection_Ascending) {
    return pageCollation<nameSort>(c(column) >= cursor.key) &&
           (pageCollation<nameSort>(c(column) > cursor.key) || c(idColumn) > cursor.id);
  }
  else {
    return pageCollation<nameSort>(c(column) <= cursor.key) &&
           (pageCollation<nameSort>(c(column) < cursor.key) || c(idColumn) < cursor.id);
  }
}

template <typename Column>
auto pageOrder(const Column& column, bool ascending)
{
  const auto order = sqlite_orm::order_by(column);
  return ascending ? order.asc() : order.desc();
}

template <bool nameSort, typename Column, typename Id>
auto pageOrder(const Column& column, Id id, bool ascending)
{
  return sqlite_orm::multi_order_by(pageCollation<nameSort>(pageOrder(column, ascending)),
                                    pageOrder(id, ascending));
}

} // namespace openpressod::db

#endif // PAGINATION_HPP
