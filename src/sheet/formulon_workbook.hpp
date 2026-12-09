#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "sheet/pivot_table.hpp"

struct fm_workbook;

namespace textlt {

struct FormulonPivotCell {
    uint32_t row;
    uint32_t column;
    int32_t kind;
    int32_t value_kind;
    uint32_t depth;
    int32_t expansion;
    std::string field_name;
    std::string number_format;
    std::string text;
    std::optional<double> number;
};

class FormulonWorkbook {
public:
    FormulonWorkbook();
    explicit FormulonWorkbook(const std::vector<uint8_t>& bytes);
    std::vector<uint8_t> SaveXlsx();
    std::optional<size_t> FindSheet(const std::string& name) const;
    std::optional<size_t> FindPivot(size_t sheet, const std::string& name) const;
    std::vector<FormulonPivotCell> ReadPivot(size_t sheet, size_t pivot) const;
    std::vector<PivotValueSetting> PivotValueSettings(size_t sheet, size_t pivot) const;
    void UpdatePivotValueSummaries(size_t sheet, size_t pivot, const std::vector<PivotSummary>& summaries);
    void AddPivotValueFields(size_t sheet, size_t pivot, const std::vector<PivotValueField>& fields);
    void RefreshPivot(size_t sheet, size_t pivot);
    fm_workbook* Get() const { return workbook_.get(); }

private:
    void CheckPivotFits(size_t sheet, size_t pivot) const;

    struct Destroy {
        void operator()(fm_workbook* workbook) const;
    };
    std::unique_ptr<fm_workbook, Destroy> workbook_;
};

int32_t FormulonAggregation(PivotSummary summary);
void RequireFormulon(int32_t status, const char* operation);

} // namespace textlt
