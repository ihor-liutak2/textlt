#pragma once

#include <string>
#include <vector>

#include "ftxui/component/component.hpp"
#include "sheet/pivot_table.hpp"

namespace textlt {

class PivotConditionEditor {
public:
    PivotConditionEditor();

    void Open(const PivotSettings& settings, bool date1904);
    void Apply(PivotEdit& edit) const;
    ftxui::Component View() const { return controls_; }
    ftxui::Element Render();

private:
    void SelectFamily();
    bool CanAdd() const;
    bool IsNew() const { return selected_ == 0; }

    std::vector<PivotFilterSetting> saved_;
    std::vector<std::string> entries_, descriptions_, fields_, measures_, families_, conditions_;
    std::vector<uint32_t> field_indices_;
    std::vector<int> family_indices_, condition_indices_;
    int selected_ = 0, field_ = 0, measure_ = 0, family_ = 0, condition_ = 0;
    bool remove_ = false, date1904_ = false;
    std::string lower_, upper_;
    ftxui::Component controls_, entry_control_, field_control_, measure_control_, family_control_,
        condition_control_, lower_control_, upper_control_, remove_control_;
};

} // namespace textlt
