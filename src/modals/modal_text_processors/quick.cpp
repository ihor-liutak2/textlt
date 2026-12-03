namespace {

enum QuickTab : size_t { Quick, Word, Paragraph, Markdown, Code, JsonTab };

struct QuickTabSpec {
    char key;
    const char* label;
    const char* filename;
};

constexpr std::array kQuickTabs = {
    QuickTabSpec{'q', "Q Quick", "quick_text_commands.json"},
    QuickTabSpec{'w', "W Word", "quick_word_commands.json"},
    QuickTabSpec{'p', "P Paragraph", "quick_paragraph_commands.json"},
    QuickTabSpec{'m', "M Markdown", "quick_markdown_commands.json"},
    QuickTabSpec{'c', "C Code", "quick_code_commands.json"},
    QuickTabSpec{'j', "J JSON", "quick_json_commands.json"},
};

char QuickSlotKey(size_t index) {
    return "1234567890"[index];
}

int QuickDigitIndex(char digit) {
    return digit == '0' ? 9 : digit - '1';
}

} // namespace

void TextProcessorsModalContent::BuildQuickControls() {
    quick_tab_boxes_.resize(kQuickTabs.size());
    ftxui::MenuOption menu = ftxui::MenuOption::Vertical();
    menu.on_enter = [this] { ActivateQuickSlot(quick_selected_); };
    menu.entries_option.transform = [this](const ftxui::EntryState& state) {
        using namespace ftxui;
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        Element row = hbox({
            text(std::string(" ") + QuickSlotKey(state.index)) | size(WIDTH, EQUAL, 4),
            text(state.label), filler(),
        }) | reflect(quick_slot_boxes_[state.index]);
        return state.active ? row | bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg)
                            : row | color(theme.modal_text_color);
    };
    quick_menu_ = ftxui::Menu(&quick_labels_, &quick_selected_, menu);

    ftxui::InputOption input;
    input.multiline = false;
    input.on_enter = [this] { RemoveQuick(); };
    remove_input_ = ClipboardController::MakeInput(&remove_number_, "Slot number", input);
    quick_controls_ = ftxui::Container::Vertical({
        ftxui::Maybe(quick_menu_, [this] { return !removing_; }),
        ftxui::Maybe(remove_input_, [this] { return removing_; }),
    });
}

bool TextProcessorsModalContent::LoadQuickSlots() {
    const auto path = TextParserManager::UserConfigDirectory() / kQuickTabs[quick_tab_].filename;
    std::error_code error;
    QuickSlots slots{};
    if (std::filesystem::exists(path, error)) {
        const Json saved = LoadJsonValue(path);
        if (!saved.is_array() || saved.size() > slots.size()) {
            status_ = "Cannot read quick text commands.";
            status_is_error_ = true;
            return false;
        }
        try {
            for (size_t i = 0; i < saved.size(); ++i) {
                const auto& item = saved[i];
                if (item.is_null()) continue;
                QuickCommand command;
                item.at("id").get_to(command.id);
                item.at("name").get_to(command.name);
                item.at("params").get_to(command.params);
                item.at("repeat").get_to(command.repeat);
                if (command.id.empty() || command.repeat < 1 || command.repeat > 50) {
                    status_ = "Invalid quick command in slot " + std::string(1, QuickSlotKey(i)) + ".";
                    status_is_error_ = true;
                    return false;
                }
                slots[i] = std::move(command);
            }
        } catch (const Json::exception&) {
            status_ = "Invalid quick text command settings.";
            status_is_error_ = true;
            return false;
        }
    } else if (error) {
        status_ = error.message();
        status_is_error_ = true;
        return false;
    } else {
        struct DefaultCommand {
            const char* id = nullptr;
            const char* label = nullptr;
            const char* case_mode = nullptr;
        };
        constexpr std::array<std::array<DefaultCommand, 10>, kQuickTabs.size()> defaults{{
            {{{"builtin_text_cleanup_normalize_spaces"},
              {"builtin_trim_trailing_spaces"},
              {"builtin_text_cleanup_join_broken_lines"},
              {"builtin_punctuation_fix_spaces"},
              {"builtin_toggle_case"},
              {"builtin_markdown_bullet_list"},
              {"builtin_markdown_numbered_list"},
              {"builtin_sort_lines_az"},
              {"builtin_unique_lines"},
              {"builtin_markdown_strip_formatting"}}},
            {{{"builtin_change_case", "Uppercase", "upper"},
              {"builtin_change_case", "Lowercase", "lower"},
              {"builtin_change_case", "Capitalize", "title"},
              {"builtin_toggle_case"}}},
            {{{"builtin_text_cleanup_normalize_spaces"},
              {"builtin_paragraph_unwrap"},
              {"builtin_punctuation_fix_spaces"},
              {"builtin_paragraph_wrap"}}},
            {{{"builtin_markdown_bullet_list"},
              {"builtin_markdown_numbered_list"},
              {"builtin_markdown_strip_formatting"},
              {"builtin_markdown_quote_block"}}},
            {{{"builtin_indent_lines"},
              {"builtin_outdent_lines"},
              {"builtin_trim_trailing_spaces"},
              {"builtin_convert_4_spaces_to_2"},
              {"builtin_convert_2_spaces_to_4"}}},
            {{{"builtin_json_format", "Format / Beautify"},
              {"builtin_json_validate"},
              {"builtin_json_minify"},
              {"builtin_json_find_key", "Search Key"},
              {"builtin_json_find_value", "Search Value"},
              {"builtin_json_pointer"},
              {"builtin_json_filter_array"},
              {"builtin_json_sort_keys"},
              {"builtin_json_escape_string"},
              {"builtin_json_compare", "Compare JSON"}}},
        }};
        const auto& tab_defaults = defaults[quick_tab_];
        for (size_t i = 0; i < tab_defaults.size() && tab_defaults[i].id; ++i) {
            const auto& entry = tab_defaults[i];
            const auto* parser = manager_.FindParser(entry.id);
            if (!parser) {
                status_ = "Cannot initialize quick panel: processor unavailable.";
                status_is_error_ = true;
                return false;
            }
            QuickCommand command{parser->id, entry.label ? entry.label : parser->name, {}, parser->repeat_default};
            for (const auto& param : parser->params) {
                command.params.emplace(param.id, param.default_value);
            }
            if (entry.case_mode) command.params["mode"] = entry.case_mode;
            slots[i] = std::move(command);
        }
        if (quick_tab_ != Quick) {
            quick_slots_ = std::move(slots);
            RefreshQuickLabels();
            return true;
        }
        return SaveQuickSlots(slots);
    }
    quick_slots_ = std::move(slots);
    RefreshQuickLabels();
    return true;
}

bool TextProcessorsModalContent::SaveQuickSlots(const QuickSlots& slots) {
    Json saved = Json::array();
    for (const auto& slot : slots) {
        if (slot) {
            saved.push_back({{"id", slot->id}, {"name", slot->name},
                             {"repeat", slot->repeat}, {"params", slot->params}});
        } else {
            saved.push_back(nullptr);
        }
    }
    if (!WriteJsonAtomically(TextParserManager::UserConfigDirectory() / kQuickTabs[quick_tab_].filename, saved)) {
        status_ = "Cannot save quick text commands.";
        status_is_error_ = true;
        return false;
    }
    quick_slots_ = slots;
    RefreshQuickLabels();
    status_is_error_ = false;
    return true;
}

void TextProcessorsModalContent::RefreshQuickLabels() {
    quick_labels_.clear();
    for (const auto& slot : quick_slots_) {
        if (!slot) {
            quick_labels_.push_back("—");
            continue;
        }
        std::string label = slot->name;
        if (const auto* parser = manager_.FindParser(slot->id); parser && !IsJsonProcessor(*parser)) {
            for (const auto& param : parser->params) {
                const auto saved = slot->params.find(param.id);
                if (saved != slot->params.end() && (param.id != "mode" || label == parser->name)) {
                    label += "  " + param.label + "=" + saved->second;
                }
            }
        }
        if (slot->repeat > 1) label += "  ×" + std::to_string(slot->repeat);
        quick_labels_.push_back(std::move(label));
    }
}

bool TextProcessorsModalContent::BeginQuickAssignment() {
    QuickCommand command;
    if (!ValidateCurrentInputs(command.params, command.repeat, status_)) {
        status_is_error_ = true;
        return false;
    }
    const auto* parser = SelectedParser();
    command.id = parser->id;
    command.name = parser->name;
    pending_quick_command_ = std::move(command);
    quick_mode_ = true;
    SwitchQuickTab(Quick);
    return true;
}

void TextProcessorsModalContent::CancelQuickAssignment() {
    pending_quick_command_.reset();
    quick_mode_ = false;
    status_ = "Quick slot assignment canceled.";
    status_is_error_ = false;
}

void TextProcessorsModalContent::AssignQuickSlot(int index) {
    quick_selected_ = index;
    if (!LoadQuickSlots()) return;
    if (quick_slots_[index]) {
        status_ = "Slot is occupied. Choose an empty slot or press Esc.";
        status_is_error_ = true;
        return;
    }
    QuickSlots slots = quick_slots_;
    slots[index] = pending_quick_command_;
    if (!SaveQuickSlots(slots)) return;

    status_ = "Added " + pending_quick_command_->name + " to " +
        std::string(kQuickTabs[quick_tab_].label + 2) + " slot " + QuickSlotKey(index) + ".";
    pending_quick_command_.reset();
    quick_mode_ = false;
}

void TextProcessorsModalContent::ActivateQuickSlot(int index) {
    if (AssigningQuickSlot()) AssignQuickSlot(index);
    else RunQuick(index);
}

bool TextProcessorsModalContent::QuickTabVisible(size_t tab) const {
    return tab <= Paragraph ||
        (tab == Markdown && quick_file_kind_ == QuickFileKind::Markdown) ||
        (tab == Code && (quick_file_kind_ == QuickFileKind::Code || quick_file_kind_ == QuickFileKind::Json)) ||
        (tab == JsonTab && quick_file_kind_ == QuickFileKind::Json);
}

void TextProcessorsModalContent::SwitchQuickTab(size_t tab) {
    quick_tab_ = tab;
    quick_selected_ = 0;
    removing_ = false;
    report_text_.clear();
    quick_slots_ = {};
    RefreshQuickLabels();

    quick_target_ = quick_has_selection_ ? ProcessorTarget::Selection : ProcessorTarget::Paragraph;
    if (tab == Code) {
        quick_target_ = ProcessorTarget::Lines;
    } else if (tab == JsonTab && !quick_has_selection_) {
        quick_target_ = ProcessorTarget::Document;
    } else if (!quick_has_selection_) {
        if (tab == Word) quick_target_ = ProcessorTarget::Word;
        if (tab == Paragraph || tab == Markdown) quick_target_ = ProcessorTarget::ParagraphBlock;
    }

    quick_slots_loaded_ = LoadQuickSlots();
    if (quick_slots_loaded_) UpdateQuickHint();
    quick_menu_->TakeFocus();
}

std::string TextProcessorsModalContent::QuickTargetLabel() const {
    switch (quick_target_) {
        case ProcessorTarget::Selection: return "Selected text";
        case ProcessorTarget::Word: return "Word at caret";
        case ProcessorTarget::Paragraph:
        case ProcessorTarget::ParagraphBlock: return "Current paragraph";
        case ProcessorTarget::Lines: return quick_has_selection_ ? "Selected lines" : "Current line";
        case ProcessorTarget::Document: return "Whole document";
    }
    return {};
}

void TextProcessorsModalContent::UpdateQuickHint() {
    status_is_error_ = false;
    status_ = AssigningQuickSlot()
        ? "Press 1–0 to assign an empty slot. Esc cancels."
        : "Press 1–0 to run   ↑↓ Select   Enter Run   Esc Close";
}

void TextProcessorsModalContent::OpenQuick(bool use_paragraph, QuickFileKind file_kind) {
    CloseJsonPopup();
    quick_mode_ = true;
    pending_quick_command_.reset();
    quick_file_kind_ = file_kind;
    quick_has_selection_ = !use_paragraph;
    Reload();
    if (status_is_error_) {
        quick_tab_ = Quick;
        quick_selected_ = 0;
        removing_ = false;
        quick_slots_loaded_ = false;
        quick_slots_ = {};
        RefreshQuickLabels();
        return;
    }
    SwitchQuickTab(Quick);
}

void TextProcessorsModalContent::RunQuick(int index) {
    quick_selected_ = index;
    if (!quick_slots_loaded_) return;
    const auto& slot = quick_slots_.at(index);
    report_text_.clear();
    if (!slot) {
        status_ = "Empty slot. Use Add to Quick Panel in Text Processors.";
        status_is_error_ = false;
        return;
    }
    const auto* parser = manager_.FindParser(slot->id);
    if (!parser) {
        status_ = "Processor unavailable: " + slot->name;
        status_is_error_ = true;
        return;
    }
    if (IsJsonProcessor(*parser) && !parser->params.empty()) {
        for (size_t index = 0; index < parser->params.size() && index < param_values_.size(); ++index) {
            const auto& param = parser->params[index];
            const auto saved = slot->params.find(param.id);
            param_values_[index] = saved == slot->params.end() ? param.default_value : saved->second;
            param_cursors_[index] = static_cast<int>(param_values_[index].size());
        }
        PromptForJsonParameters(parser, [this, parser, repeat = slot->repeat, target = quick_target_] {
            std::unordered_map<std::string, std::string> params;
            if (!ReadParameters(*parser, params, status_)) {
                status_is_error_ = true;
                return;
            }
            ApplyConfigured(*parser, params, repeat, target);
        });
        return;
    }
    ApplyConfigured(*parser, slot->params, slot->repeat, quick_target_);
}

void TextProcessorsModalContent::PromptRemoveQuick() {
    if (!quick_slots_loaded_) return;
    removing_ = true;
    remove_number_.clear();
    report_text_.clear();
    status_ = "Enter the slot number to remove, then press Enter. Esc cancels.";
    status_is_error_ = false;
    remove_input_->TakeFocus();
}

void TextProcessorsModalContent::RemoveQuick() {
    int index = -1;
    if (remove_number_.empty()) {
        index = quick_selected_;
    } else if (remove_number_ == "10") {
        index = 9;
    } else if (remove_number_.size() == 1 && remove_number_[0] >= '0' && remove_number_[0] <= '9') {
        index = QuickDigitIndex(remove_number_[0]);
    }
    if (index < 0 || !quick_slots_.at(index)) {
        status_ = "Enter an occupied slot key from 1–0.";
        status_is_error_ = true;
        return;
    }
    const auto previous = *quick_slots_[index];
    if (!LoadQuickSlots()) return;
    const auto& current = quick_slots_[index];
    if (!current || current->id != previous.id || current->params != previous.params ||
        current->repeat != previous.repeat) {
        status_ = "That slot changed. Check the list and enter the number again.";
        status_is_error_ = true;
        return;
    }
    QuickSlots slots = quick_slots_;
    slots[index].reset();
    if (!SaveQuickSlots(slots)) return;
    removing_ = false;
    quick_selected_ = index;
    quick_menu_->TakeFocus();
    status_ = std::string("Removed quick command from slot ") + QuickSlotKey(index) + ".";
}

bool TextProcessorsModalContent::HandleQuickKey(ftxui::Event event) {
    if (!quick_mode_) return false;
    if (removing_ && event == ftxui::Event::Escape) {
        removing_ = false;
        quick_menu_->TakeFocus();
        status_ = "Removal canceled.";
        status_is_error_ = false;
        return true;
    }
    if (removing_) return false;
    if (AssigningQuickSlot() && event == ftxui::Event::Escape) {
        CancelQuickAssignment();
        return true;
    }
    if (AssigningQuickSlot() && quick_menu_->Focused() && event == ftxui::Event::Return) {
        AssignQuickSlot(quick_selected_);
        return true;
    }
    if (event.is_mouse()) {
        const auto& mouse = event.mouse();
        if (mouse.button == ftxui::Mouse::Left && mouse.motion == ftxui::Mouse::Pressed) {
            for (size_t tab = 0; tab < kQuickTabs.size(); ++tab) {
                if (QuickTabVisible(tab) && quick_tab_boxes_[tab].Contain(mouse.x, mouse.y)) {
                    SwitchQuickTab(tab);
                    return true;
                }
            }
            if (quick_tab_ == JsonTab && !AssigningQuickSlot()) {
                for (size_t index = 0; index < quick_slot_boxes_.size(); ++index) {
                    if (quick_slot_boxes_[index].Contain(mouse.x, mouse.y)) {
                        ActivateQuickSlot(static_cast<int>(index));
                        return true;
                    }
                }
            }
        }
        return false;
    }
    if (!event.is_character() || event.input().size() != 1) return false;

    const char key = static_cast<char>(std::tolower(static_cast<unsigned char>(event.input()[0])));
    if (key >= '0' && key <= '9') {
        ActivateQuickSlot(QuickDigitIndex(key));
        return true;
    }
    for (size_t tab = 0; tab < kQuickTabs.size(); ++tab) {
        if (QuickTabVisible(tab) && key == kQuickTabs[tab].key) {
            SwitchQuickTab(tab);
            return true;
        }
    }
    return false;
}

ftxui::Element TextProcessorsModalContent::RenderQuick() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements tabs;
    for (size_t tab = 0; tab < kQuickTabs.size(); ++tab) {
        if (!QuickTabVisible(tab)) continue;
        if (!tabs.empty()) tabs.push_back(text(" "));
        tabs.push_back(RenderModalTabButton(theme, kQuickTabs[tab].label, tab == quick_tab_) |
            reflect(quick_tab_boxes_[tab]));
    }
    tabs.push_back(filler());
    Elements rows = {
        hbox(std::move(tabs)),
        separator() | color(theme.modal_border),
        text(AssigningQuickSlot() ? " Assign · " + pending_quick_command_->name
                                  : " Target · " + QuickTargetLabel()) | color(theme.modal_text_color),
        quick_menu_->Render() | frame | flex,
    };
    if (removing_) {
        rows.push_back(hbox({text(std::string(" Remove slot (default ") + QuickSlotKey(quick_selected_) + "): "),
                             remove_input_->Render() | xflex}));
    }
    if (!report_text_.empty()) rows.push_back(RenderReportPreview());
    return vbox(std::move(rows));
}
