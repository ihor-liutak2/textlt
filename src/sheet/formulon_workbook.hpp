#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "sheet/pivot_table.hpp"

struct fm_workbook;

namespace textlt {

struct Cell;
struct CellAddress;
class CellRange;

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

class FormulonAppliedEditError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Defer calculation until a logical edit is complete. Begin lazily because
// even restoring automatic mode on an unchanged workbook advances cycles.
class FormulonEditBatch {
public:
    explicit FormulonEditBatch(fm_workbook* book) : book_(book) {}
    FormulonEditBatch(const FormulonEditBatch&) = delete;
    FormulonEditBatch& operator=(const FormulonEditBatch&) = delete;
    ~FormulonEditBatch();
    fm_workbook* Begin();
    void Finish();

private:
    fm_workbook* book_;
    std::optional<int32_t> mode_;
};

class FormulonWorkbook {
public:
    FormulonWorkbook();
    explicit FormulonWorkbook(const std::vector<uint8_t>& bytes);
    std::vector<uint8_t> SaveXlsx();
    void SetCell(size_t sheet, CellAddress address, const Cell& cell);
    std::optional<size_t> FindSheet(const std::string& name) const;
    std::optional<size_t> FindPivot(size_t sheet, const std::string& name) const;
    std::vector<FormulonPivotCell> ReadPivot(size_t sheet, size_t pivot) const;
    std::vector<PivotValueSetting> PivotValueSettings(size_t sheet, size_t pivot) const;
    PivotSettings ReadPivotSettings(size_t sheet, size_t pivot) const;
    void EditPivot(size_t sheet, size_t pivot, const PivotEdit& edit);
    void AddPivotValueFields(size_t sheet, size_t pivot, const std::vector<PivotValueField>& fields);
    void CreatePivot(size_t source, const CellRange& range, size_t destination, CellAddress anchor,
        const std::string& name, const PivotFields& fields, const std::vector<PivotValueField>& values,
        const Cell* filter, const std::function<void(const CellRange&)>& validate_output = {});
    void RefreshPivot(size_t sheet, size_t pivot);
    CellRange CheckPivotFits(size_t sheet, size_t pivot) const;
    fm_workbook* Get() const { return workbook_.get(); }

private:

    struct Destroy {
        void operator()(fm_workbook* workbook) const;
    };
    std::unique_ptr<fm_workbook, Destroy> workbook_;
};

int32_t FormulonAggregation(PivotSummary summary);
void RequireFormulon(int32_t status, const char* operation);

} // namespace textlt
