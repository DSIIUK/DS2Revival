#pragma once
#include <string>
#include <vector>

namespace options {
// The search of the Revival page: the rows of every category that match what was typed, the best first (indices into gen::kRows).
// Every typed word has to be found in a row: at the beginning of a word, or (three letters and more) anywhere. Rows are ranked by where the weakest
// of the words was found: the label, then the ini key and the category, then the help text. Case and accents do not matter, and a translated page
// is searched in its own words and in English. An empty result for a query without a single letter or digit.
std::vector<int> SearchRows(const std::string& query);
}  // namespace options
