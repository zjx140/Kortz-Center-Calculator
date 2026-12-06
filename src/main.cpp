#include "optimizer.h"
#include "primary_targets.h"
#include "target_names.h"

#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <imm.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr wchar_t kWindowClass[] = L"KortzCenterCalculatorWindow";
constexpr COLORREF kTextColor = RGB(29, 45, 50);
constexpr COLORREF kMutedColor = RGB(87, 107, 112);
constexpr UINT kRefreshTargetOptionsMessage = WM_APP + 1;

enum ControlId {
    IDC_PLAYER_COUNT = 100,
    IDC_LANGUAGE,
    IDC_DIFFICULTY,
    IDC_TARGET_COMBO,
    IDC_VALUE_EDIT,
    IDC_DESIGNATED,
    IDC_ADD_BUTTON,
    IDC_REFERENCE_LABEL,
    IDC_LOOT_LIST,
    IDC_REMOVE_BUTTON,
    IDC_CLEAR_BUTTON,
    IDC_CALCULATE_BUTTON,
    IDC_RESULT_EDIT,
    IDC_STATUS_LABEL,
    IDC_EXPORT_BUTTON,
    IDC_PRIMARY_TARGET,
    IDC_WEEKLY_FIRST,
    IDC_RETAIN_PRIMARY,
};

struct CatalogItem {
    std::wstring name;
    std::wstring location;
    int capacityPercent;
    std::int64_t minValue;
    std::int64_t maxValue;
    bool requiresMultiplayer;
};

HINSTANCE g_instance = nullptr;
HFONT g_font = nullptr;
HFONT g_titleFont = nullptr;
HBRUSH g_backgroundBrush = nullptr;
HWND g_mainWindow = nullptr;
HWND g_playerCountCombo = nullptr;
HWND g_playerCountLabel = nullptr;
HWND g_languageCombo = nullptr;
HWND g_languageLabel = nullptr;
HWND g_difficultyCombo = nullptr;
HWND g_difficultyLabel = nullptr;
HWND g_primaryTargetCombo = nullptr;
HWND g_primaryTargetLabel = nullptr;
HWND g_weeklyFirstCheck = nullptr;
HWND g_retainPrimaryCheck = nullptr;
HWND g_targetCombo = nullptr;
HWND g_valueEdit = nullptr;
HWND g_designatedCheck = nullptr;
HWND g_addButton = nullptr;
HWND g_referenceLabel = nullptr;
HWND g_lootList = nullptr;
HWND g_removeButton = nullptr;
HWND g_clearButton = nullptr;
HWND g_calculateButton = nullptr;
HWND g_exportButton = nullptr;
HWND g_resultEdit = nullptr;
HWND g_statusLabel = nullptr;
HWND g_inputGroup = nullptr;
HWND g_listGroup = nullptr;
HWND g_resultGroup = nullptr;
HWND g_titleLabel = nullptr;
HWND g_subtitleLabel = nullptr;
HWND g_targetLabel = nullptr;
HWND g_valueLabel = nullptr;

std::vector<CatalogItem> g_catalog;
std::vector<kortz::LootInput> g_inputs;
bool g_traditionalChinese = false;
bool g_uiInitialized = false;
bool g_rebuildingTargetOptions = false;
std::wstring g_targetFilterText;

void refreshLanguageUi();
void updateReferenceLabel();

std::wstring localize(std::wstring_view simplified) {
    if (!g_traditionalChinese || simplified.empty()) {
        return std::wstring(simplified);
    }
    const int sourceLength = static_cast<int>(simplified.size());
    const int convertedLength = LCMapStringEx(
        L"zh-CN", LCMAP_TRADITIONAL_CHINESE,
        simplified.data(), sourceLength, nullptr, 0, nullptr, nullptr, 0);
    if (convertedLength <= 0) {
        return std::wstring(simplified);
    }
    std::wstring converted(static_cast<std::size_t>(convertedLength), L'\0');
    LCMapStringEx(L"zh-CN", LCMAP_TRADITIONAL_CHINESE,
                  simplified.data(), sourceLength, converted.data(), convertedLength,
                  nullptr, nullptr, 0);
    return converted;
}

std::wstring_view localizedTargetName(std::wstring_view simplified) {
    return kortz::targetNameForLanguage(simplified, g_traditionalChinese);
}

void setLocalizedText(HWND window, std::wstring_view simplified) {
    const auto text = localize(simplified);
    SetWindowTextW(window, text.c_str());
}

int showLocalizedMessage(std::wstring_view message, std::wstring_view title, UINT type) {
    const auto localizedMessage = localize(message);
    const auto localizedTitle = localize(title);
    return MessageBoxW(g_mainWindow, localizedMessage.c_str(), localizedTitle.c_str(), type);
}

std::wstring formatNumber(std::uint64_t value) {
    auto digits = std::to_wstring(value);
    for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) {
        digits.insert(static_cast<std::size_t>(i), L",");
    }
    return digits;
}

std::wstring formatCurrency(std::uint64_t value) {
    return L"$" + formatNumber(value);
}

std::wstring formatShare(const kortz::EqualShare& share, std::wstring_view unit = L" / 人") {
    std::wstring text = formatCurrency(share.perPlayer);
    text += unit;
    if (share.roundingRemainder != 0) {
        text = localize(L"约 ") + text + localize(L"（余 ") +
               formatCurrency(share.roundingRemainder) +
               localize(L" 由游戏最终结算取整）");
    }
    return text;
}

std::wstring getWindowText(HWND window) {
    const int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<std::size_t>(length + 1), L'\0');
    if (length > 0) {
        GetWindowTextW(window, text.data(), length + 1);
    }
    text.resize(static_cast<std::size_t>(length));
    return text;
}

bool parsePositiveInteger(const std::wstring& text, std::int64_t& value) {
    std::wstring digits;
    for (const wchar_t ch : text) {
        if (std::iswdigit(ch)) {
            digits.push_back(ch);
        }
    }
    if (digits.empty()) {
        return false;
    }
    try {
        value = std::stoll(digits);
    } catch (...) {
        return false;
    }
    return value > 0;
}

int playerCount() {
    const int selection = ComboBox_GetCurSel(g_playerCountCombo);
    return selection >= 0 ? selection + 1 : 1;
}

bool isMultiplayer() {
    return playerCount() >= 2;
}

bool isHardDifficulty() {
    return ComboBox_GetCurSel(g_difficultyCombo) == 1;
}

const kortz::PrimaryTarget* selectedPrimaryTarget() {
    const int selection = ComboBox_GetCurSel(g_primaryTargetCombo);
    if (selection <= 0 || static_cast<std::size_t>(selection) > kortz::kPrimaryTargets.size()) {
        return nullptr;
    }
    return &kortz::kPrimaryTargets[static_cast<std::size_t>(selection - 1)];
}

void updatePrimaryTargetControls() {
    const auto* target = selectedPrimaryTarget();
    const bool canRetain = target && target->canRetain;
    if (!target) {
        Button_SetCheck(g_weeklyFirstCheck, BST_UNCHECKED);
    }
    if (!canRetain) {
        Button_SetCheck(g_retainPrimaryCheck, BST_UNCHECKED);
    }
    EnableWindow(g_weeklyFirstCheck, target != nullptr);
    EnableWindow(g_retainPrimaryCheck, canRetain);
}

void addCatalogItems(const std::vector<std::wstring>& names,
                     const wchar_t* location,
                     int capacity,
                     std::int64_t minValue,
                     std::int64_t maxValue,
                     bool requiresMultiplayer) {
    for (const auto& name : names) {
        g_catalog.push_back({name, location, capacity, minValue, maxValue, requiresMultiplayer});
    }
}

void buildCatalog() {
    addCatalogItems({L"科卡尔戒指", L"装饰艺术戒指", L"古董戒指"},
                    L"普通区域", 10, 28000, 35000, false);
    addCatalogItems({L"皇家科卡尔蛋", L"欣喜科卡尔蛋", L"装饰科卡尔蛋", L"深渊科卡尔蛋",
                     L"绿色科卡尔蛋", L"飞龙科卡尔蛋", L"森林科卡尔蛋"},
                    L"普通区域", 20, 50000, 64000, false);
    addCatalogItems({L"科卡尔卡卡内特（红色尖晶石）", L"科卡尔卡卡内特（翡翠）",
                     L"科卡尔卡卡内特（蓝宝石）", L"科卡尔卡卡内特（帝王托帕石）",
                     L"科卡尔卡卡内特（黄钻石）", L"科卡尔卡卡内特（坦桑石）"},
                    L"普通区域", 30, 77500, 100000, false);
    addCatalogItems({L"大理石萨比诺斑克里奥尔马", L"象牙白荷兰温血马", L"金色土库曼马",
                     L"银色花斑马", L"浅粉色安达卢西亚马"},
                    L"普通区域", 30, 77500, 100000, false);
    addCatalogItems({L"勿忘死亡（翡翠）", L"勿忘死亡（红宝石）", L"勿忘死亡（金）",
                     L"勿忘死亡（紫晶）", L"勿忘死亡（蓝宝石）", L"勿忘死亡（钻石）"},
                    L"普通区域", 30, 77500, 100000, false);

    const std::vector<std::wstring> bracelets = {
        L"科卡尔手镯", L"法老手镯", L"拜占庭式圆环", L"古董圆环"};
    addCatalogItems(bracelets, L"普通区域", 10, 28000, 35000, false);
    addCatalogItems(bracelets, L"202展览室", 10, 42000, 53000, true);
    addCatalogItems({L"装饰艺术圆环"}, L"202展览室", 10, 42000, 53000, true);
    addCatalogItems({L"陨石碎片"}, L"202展览室", 20, 70000, 96000, true);

    const std::vector<std::wstring> statues = {
        L"生育女神像（红木）", L"生育女神像（金）", L"生育女神像（银）",
        L"生育女神像（铜）", L"生育女神像（象牙）"};
    addCatalogItems(statues, L"普通区域", 20, 50000, 64000, false);
    addCatalogItems(statues, L"202展览室", 20, 70000, 96000, true);

    addCatalogItems({L"祖母绿宝石", L"红宝石", L"黄托帕宝石", L"坦桑石宝石",
                     L"海蓝宝石", L"灰尖晶宝石", L"紫色蓝宝石"},
                    L"202展览室", 30, 100000, 127500, true);
    addCatalogItems({L"阿尔杰农的维纳斯（金）", L"阿尔杰农的维纳斯（银）",
                     L"阿尔杰农的维纳斯（铜）", L"阿尔杰农的维纳斯（象牙）",
                     L"阿尔杰农的维纳斯（大理石）"},
                    L"202展览室", 30, 100000, 127500, true);
    addCatalogItems({L"送客", L"我完蛋了？", L"见我否", L"公爵夫人", L"说明一下",
                     L"领袖", L"肯尼斯人道编辑", L"橙子镇"},
                    L"普通区域", 50, 102500, 122500, false);
    addCatalogItems({L"伟大回头路", L"勿忘蓝图"},
                    L"202展览室", 50, 140000, 162500, true);
    addCatalogItems({L"仙人掌朋友", L"金贵小狗", L"第69号秋千研究", L"猎人被猎"},
                    L"金库", 50, 70000, 92500, false);
    addCatalogItems({L"运送卡车战利品"}, L"运送卡车", 30, 105000, 140000, false);
}

HWND makeControl(DWORD exStyle,
                 const wchar_t* className,
                 const wchar_t* text,
                 DWORD style,
                 int id) {
    return CreateWindowExW(exStyle, className, text, style | WS_CHILD | WS_VISIBLE,
                           0, 0, 0, 0, g_mainWindow,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_instance, nullptr);
}

void setFont(HWND window, HFONT font = nullptr) {
    SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : g_font), TRUE);
}

void rebuildPlayerCountOptions() {
    const int previousSelection = std::max(0, ComboBox_GetCurSel(g_playerCountCombo));
    ComboBox_ResetContent(g_playerCountCombo);
    const wchar_t* options[] = {L"1 人（单人）", L"2 人", L"3 人", L"4 人"};
    for (const auto* option : options) {
        const auto displayed = localize(option);
        ComboBox_AddString(g_playerCountCombo, displayed.c_str());
    }
    ComboBox_SetCurSel(g_playerCountCombo, previousSelection);
}

void rebuildDifficultyOptions() {
    const int previousSelection = std::max(0, ComboBox_GetCurSel(g_difficultyCombo));
    ComboBox_ResetContent(g_difficultyCombo);
    const wchar_t* options[] = {
        L"简单（每项奖励 $50,000）",
        L"困难（每项奖励 $100,000）",
    };
    for (const auto* option : options) {
        const auto displayed = localize(option);
        ComboBox_AddString(g_difficultyCombo, displayed.c_str());
    }
    ComboBox_SetCurSel(g_difficultyCombo, previousSelection);
}

void rebuildPrimaryTargetOptions() {
    const int previousSelection = std::max(0, ComboBox_GetCurSel(g_primaryTargetCombo));
    ComboBox_ResetContent(g_primaryTargetCombo);
    ComboBox_AddString(g_primaryTargetCombo, localize(L"未选择").c_str());
    for (const auto& target : kortz::kPrimaryTargets) {
        const std::wstring displayed(localizedTargetName(target.name));
        ComboBox_AddString(g_primaryTargetCombo, displayed.c_str());
    }
    ComboBox_SetCurSel(g_primaryTargetCombo, previousSelection);
    updatePrimaryTargetControls();
}

std::optional<std::size_t> selectedCatalogIndex() {
    const int selection = ComboBox_GetCurSel(g_targetCombo);
    if (selection == CB_ERR) {
        return std::nullopt;
    }
    const LRESULT itemData = ComboBox_GetItemData(g_targetCombo, selection);
    if (itemData == CB_ERR || itemData < 0 ||
        static_cast<std::size_t>(itemData) >= g_catalog.size()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(itemData);
}

std::wstring targetDisplayLabel(const CatalogItem& item) {
    return std::wstring(localizedTargetName(item.name)) + L"  ·  " + localize(item.location) +
           L"  ·  " + std::to_wstring(item.capacityPercent) + L"%";
}

bool targetNameAlreadyAdded(std::wstring_view name) {
    return std::any_of(g_inputs.begin(), g_inputs.end(),
                       [name](const kortz::LootInput& input) {
                           return input.name == name;
                       });
}

bool containsCaseInsensitive(std::wstring_view text, std::wstring_view query) {
    if (query.empty()) {
        return true;
    }
    std::wstring loweredText(text);
    std::wstring loweredQuery(query);
    std::transform(loweredText.begin(), loweredText.end(), loweredText.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    std::transform(loweredQuery.begin(), loweredQuery.end(), loweredQuery.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return loweredText.find(loweredQuery) != std::wstring::npos;
}

void populateTargetOptions(std::wstring_view filter,
                           std::optional<std::size_t> preservedCatalogIndex,
                           bool selectFirstWhenNeeded) {
    g_rebuildingTargetOptions = true;
    ComboBox_ResetContent(g_targetCombo);
    int preservedComboIndex = CB_ERR;
    for (std::size_t catalogIndex = 0; catalogIndex < g_catalog.size(); ++catalogIndex) {
        if (targetNameAlreadyAdded(g_catalog[catalogIndex].name)) {
            continue;
        }
        const auto displayed = targetDisplayLabel(g_catalog[catalogIndex]);
        if (!containsCaseInsensitive(displayed, filter)) {
            continue;
        }
        const int comboIndex = ComboBox_AddString(g_targetCombo, displayed.c_str());
        if (comboIndex != CB_ERR && comboIndex != CB_ERRSPACE) {
            ComboBox_SetItemData(g_targetCombo, comboIndex,
                                 static_cast<LPARAM>(catalogIndex));
            if (preservedCatalogIndex && *preservedCatalogIndex == catalogIndex) {
                preservedComboIndex = comboIndex;
            }
        }
    }

    if (preservedComboIndex != CB_ERR) {
        ComboBox_SetCurSel(g_targetCombo, preservedComboIndex);
    } else if (selectFirstWhenNeeded && ComboBox_GetCount(g_targetCombo) > 0) {
        ComboBox_SetCurSel(g_targetCombo, 0);
    } else {
        SetWindowTextW(g_targetCombo, std::wstring(filter).c_str());
        SendMessageW(g_targetCombo, CB_SETEDITSEL, 0,
                     MAKELPARAM(static_cast<int>(filter.size()), static_cast<int>(filter.size())));
    }
    g_rebuildingTargetOptions = false;
}

void rebuildTargetOptions() {
    const auto preservedCatalogIndex = selectedCatalogIndex();
    g_targetFilterText.clear();
    populateTargetOptions(L"", preservedCatalogIndex, true);
}

void filterTargetOptionsFromEdit() {
    if (g_rebuildingTargetOptions) {
        return;
    }
    COMBOBOXINFO comboInfo{sizeof(comboInfo)};
    if (GetComboBoxInfo(g_targetCombo, &comboInfo) && comboInfo.hwndItem) {
        HIMC inputContext = ImmGetContext(comboInfo.hwndItem);
        if (inputContext) {
            const bool composing =
                ImmGetCompositionStringW(inputContext, GCS_COMPSTR, nullptr, 0) > 0;
            ImmReleaseContext(comboInfo.hwndItem, inputContext);
            if (composing) {
                return;
            }
        }
    }
    const auto query = getWindowText(g_targetCombo);
    const int selection = ComboBox_GetCurSel(g_targetCombo);
    if (selection != CB_ERR) {
        const int labelLength = ComboBox_GetLBTextLen(g_targetCombo, selection);
        if (labelLength >= 0) {
            std::wstring selectedLabel(static_cast<std::size_t>(labelLength + 1), L'\0');
            ComboBox_GetLBText(g_targetCombo, selection, selectedLabel.data());
            selectedLabel.resize(static_cast<std::size_t>(labelLength));
            if (query == selectedLabel) {
                return;
            }
        }
    }

    g_targetFilterText = query;
    populateTargetOptions(g_targetFilterText, std::nullopt, false);
    ComboBox_ShowDropdown(g_targetCombo, TRUE);
    updateReferenceLabel();
}

void updateListColumnHeaders() {
    const wchar_t* columns[] = {
        L"目标", L"地点", L"价值", L"背包占用", L"买家指定", L"状态"};
    for (int index = 0; index < 6; ++index) {
        auto displayed = localize(columns[index]);
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT;
        column.pszText = displayed.data();
        ListView_SetColumn(g_lootList, index, &column);
    }
}

void updateReferenceLabel() {
    const auto catalogIndex = selectedCatalogIndex();
    if (!catalogIndex) {
        const int matchCount = ComboBox_GetCount(g_targetCombo);
        if (!g_targetFilterText.empty()) {
            if (matchCount > 0) {
                const std::wstring message =
                    L"快速搜索：“" + g_targetFilterText + L"”，找到 " +
                    std::to_wstring(matchCount) + L" 项；请选择一个目标。";
                setLocalizedText(g_referenceLabel, message);
            } else {
                setLocalizedText(g_referenceLabel,
                                 L"没有找到匹配的目标，请更换搜索关键字。");
            }
        } else if (matchCount == 0 && !g_inputs.empty()) {
            setLocalizedText(g_referenceLabel,
                             L"所有可选物品均已加入清单；移除物品后会重新出现在选项中。");
        } else {
            setLocalizedText(g_referenceLabel, L"请选择目标。实际价值以侦察结果为准。");
        }
        return;
    }
    const auto& item = g_catalog[*catalogIndex];
    std::wstring text = L"参考区间：" + formatCurrency(item.minValue) + L" – " +
                        formatCurrency(item.maxValue) + L"    背包占用：" +
                        std::to_wstring(item.capacityPercent) + L"%    地点：" + item.location;
    if (item.requiresMultiplayer) {
        text += isMultiplayer() ? L"（当前人数可参与计算）" : L"（需要 2–4 人游玩）";
    }
    setLocalizedText(g_referenceLabel, text);
    SetWindowTextW(g_valueEdit, formatNumber(item.minValue).c_str());
}

void refreshListView() {
    ListView_DeleteAllItems(g_lootList);
    for (std::size_t i = 0; i < g_inputs.size(); ++i) {
        const auto& input = g_inputs[i];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(i);
        std::wstring displayedName(localizedTargetName(input.name));
        item.pszText = displayedName.data();
        item.lParam = static_cast<LPARAM>(i);
        ListView_InsertItem(g_lootList, &item);
        auto displayedLocation = localize(input.location);
        ListView_SetItemText(g_lootList, static_cast<int>(i), 1,
                             displayedLocation.data());
        auto value = formatCurrency(input.unitValue);
        ListView_SetItemText(g_lootList, static_cast<int>(i), 2, value.data());
        auto capacity = std::to_wstring(input.capacityPercent) + L"%";
        ListView_SetItemText(g_lootList, static_cast<int>(i), 3, capacity.data());
        const auto designated = localize(input.buyerDesignated ? L"是" : L"否");
        ListView_SetItemText(g_lootList, static_cast<int>(i), 4,
                             const_cast<wchar_t*>(designated.c_str()));
        const std::wstring availability = localize(
            input.requiresMultiplayer && !isMultiplayer() ? L"已排除" : L"可参与");
        ListView_SetItemText(g_lootList, static_cast<int>(i), 5,
                             const_cast<wchar_t*>(availability.c_str()));
    }
    int designatedCount = 0;
    for (const auto& input : g_inputs) {
        if (input.buyerDesignated) {
            ++designatedCount;
        }
    }
    const std::wstring status = L"已录入 " + std::to_wstring(g_inputs.size()) +
                                L" 件物品；买家指定 " +
                                std::to_wstring(designatedCount) + L" 件";
    setLocalizedText(g_statusLabel, status);
}

void calculateAndDisplay() {
    const auto* primaryTarget = selectedPrimaryTarget();
    if (g_inputs.empty() && !primaryTarget) {
        setLocalizedText(g_resultEdit,
            L"请选择主要目标，或填写侦察到的次要目标实际价值并加入清单。");
        return;
    }

    const int players = playerCount();
    const bool hard = isHardDifficulty();
    const bool weeklyFirst = Button_GetCheck(g_weeklyFirstCheck) == BST_CHECKED;
    const bool retained = Button_GetCheck(g_retainPrimaryCheck) == BST_CHECKED;
    const auto primaryValue = primaryTarget ? primaryTarget->valueFor(hard, weeklyFirst, retained) : 0;
    std::wostringstream output;
    output << localize(L"游玩人数：") << players << localize(L" 人    难度：")
           << localize(hard ? L"困难" : L"简单") << L"\r\n"
           << localize(L"主要目标：");
    if (primaryTarget) {
        output << localizedTargetName(primaryTarget->name)
               << localize(L"    每周首次：") << (weeklyFirst ? L"是" : L"否")
               << L"    保留：" << (retained ? L"是" : L"否");
    } else {
        output << localize(L"未选择");
    }
    output << L"\r\n";

    const auto formatWithPrimary = [primaryValue](std::int64_t value) {
        return formatCurrency(static_cast<std::uint64_t>(value) +
                              static_cast<std::uint64_t>(primaryValue));
    };
    const auto appendTargetValues = [&](std::int64_t secondaryValue, bool reference) {
        output << localize(reference ? L"参考获取价值（主要＋次要目标）：" :
                                      L"最终获取价值（主要＋次要目标）：")
               << formatWithPrimary(secondaryValue) << L"\r\n"
               << localize(L"主要目标价值：") << formatCurrency(primaryValue)
               << localize(L"    次要目标价值：") << formatCurrency(secondaryValue) << L"\r\n";
    };
    if (g_inputs.empty()) {
        appendTargetValues(0, false);
        output << localize(L"\r\n尚未录入次要目标。");
        SetWindowTextW(g_resultEdit, output.str().c_str());
        return;
    }

    const auto appendPlayerPayouts = [&](const kortz::EqualShare& share, bool reference) {
        if (players < 2) {
            return;
        }
        const auto label = localize(reference ? L"参考所得：" : L"确定所得：");
        if (primaryValue == 0) {
            output << L"每人" << label << formatShare(share) << L"\r\n";
            return;
        }
        const kortz::EqualShare leaderShare{share.perPlayer + primaryValue, share.roundingRemainder};
        output << localize(L"队长") << label << formatShare(leaderShare, L"") << L"\r\n"
               << localize(L"队员") << label << formatShare(share) << L"\r\n";
    };

    const std::int64_t reward = hard ? 100000 : 50000;
    const auto result = kortz::optimizeLoot(g_inputs, players, 100, reward, reward);
    const bool referenceOnly = result.exactFillRequired && !result.allBagsFull;
    appendTargetValues(result.lootValue, referenceOnly);
    output << L"\r\n";
    if (referenceOnly) {
        output << localize(L"【背包分配参考】\r\n"
                           L"结论：现有目标无法让所有玩家都恰好装满 100% 背包。\r\n"
                           L"下面显示最接近的均衡分配，仅供调整侦察清单时参考。\r\n");
    } else if (players >= 2) {
        output << localize(L"结果：所有玩家背包均已装满 100%。\r\n");
    }
    if (players >= 2) {
        output << localize(L"次要目标价值平分：") << formatCurrency(result.lootValue) << L" ÷ "
               << players << L" 人 = "
               << formatShare(result.lootShare) << L"\r\n";
    }
    if (result.designatedQuantity == 0) {
        output << localize(L"买家请求奖励：未标记买家指定物品，不计奖励。\r\n");
    } else if (result.excludedDesignated202Quantity > 0) {
        output << localize(L"买家请求奖励：无法获得；有 ")
               << result.excludedDesignated202Quantity
               << localize(L" 件买家指定物品位于 202 展览室，单人无法拿取。\r\n");
    } else if (result.designatedBonusEarned) {
        output << localize(L"买家请求奖励：已拿齐 ") << result.designatedQuantity << L" 件，";
        if (players >= 2) {
            output << formatCurrency(result.designatedBonusPerPlayer) << L" / 人 × "
                   << players << L" 人 = "
                   << formatCurrency(result.designatedBonusValue) << L"。\r\n";
        } else {
            output << localize(L"确定获得 ") << formatCurrency(result.designatedBonusValue)
                   << L"。\r\n";
        }
    } else {
        output << localize(L"买家请求奖励：当前确定收益最优方案没有拿齐全部 ")
               << result.designatedQuantity << localize(L" 件指定物品，因此不计奖励。\r\n");
    }
    output << localize(referenceOnly ? L"参考团队总收益：" :
                       players >= 2 ? L"确定团队总收益：" : L"确定总收益：")
           << formatWithPrimary(result.totalValue) << L"\r\n";
    appendPlayerPayouts(result.guaranteedShare, referenceOnly);
    output << L"\r\n";

    const auto appendPlanDetails = [&](const std::vector<kortz::PlayerResult>& planPlayers) {
        if (players >= 2) {
            output << localize(L"背包携带分配（次要目标价值由全队平分）：\r\n");
        }
        std::vector<int> chosen(g_inputs.size(), 0);
        for (std::size_t playerIndex = 0; playerIndex < planPlayers.size(); ++playerIndex) {
            const auto& player = planPlayers[playerIndex];
            output << L"玩家 " << (playerIndex + 1) << L" 背包："
                   << player.usedCapacityPercent << L"% / 100%，"
                   << localize(L"携带目标价值 ") << formatCurrency(player.totalValue) << L"\r\n";
            if (player.selections.empty()) {
                output << localize(L"  • 无可拿取目标\r\n");
            } else {
                for (const auto& selection : player.selections) {
                    chosen[selection.inputIndex] += selection.quantity;
                    const auto& input = g_inputs[selection.inputIndex];
                    const auto subtotal = input.unitValue * selection.quantity;
                    output << L"  • " << (input.buyerDesignated ? localize(L"【买家指定】") : L"")
                           << localizedTargetName(input.name) << L"［"
                           << localize(input.location) << L"］  —  "
                           << input.capacityPercent * selection.quantity << L"%，"
                           << formatCurrency(subtotal) << L"\r\n";
                }
            }
            output << L"\r\n";
        }

        bool hasUnselected = false;
        for (std::size_t i = 0; i < g_inputs.size(); ++i) {
            const auto& input = g_inputs[i];
            const int remaining = input.quantity - chosen[i];
            if (remaining > 0 && !(input.requiresMultiplayer && !isMultiplayer())) {
                if (!hasUnselected) {
                    output << localize(L"本方案无需拿取：\r\n");
                    hasUnselected = true;
                }
                output << L"  • " << (input.buyerDesignated ? localize(L"【买家指定】") : L"")
                       << localizedTargetName(input.name) << L"［" << localize(input.location)
                       << L"］\r\n";
            }
        }
    };

    appendPlanDetails(result.players);

    output << L"\r\n";
    if (result.designatedQuantity == 0) {
        output << localize(L"【精英挑战参考】\r\n"
                           L"未标记买家指定物品，暂不生成精英挑战参考方案。\r\n");
    } else if (result.excludedDesignated202Quantity > 0) {
        output << localize(L"【精英挑战参考】\r\n"
                           L"不考虑：有 ") << result.excludedDesignated202Quantity
               << localize(L" 件买家指定物品位于 202 展览室，当前单人无法拿齐。\r\n");
    } else if (!result.eliteChallenge.available) {
        output << localize(L"【精英挑战参考】\r\n"
                           L"不考虑：现有目标和背包容量无法同时拿齐全部 ")
               << result.designatedQuantity << localize(L" 件买家指定物品。\r\n");
    } else {
        const auto& elite = result.eliteChallenge;
        output << localize(L"【精英挑战参考方案】\r\n"
                           L"此方案可以拿齐全部 ") << result.designatedQuantity
               << localize(L" 件买家指定物品，但这只是精英挑战的一个必要条件。\r\n"
                           L"还需满足其他精英挑战条件；以下精英奖励仅作潜在所得参考。\r\n");
        const bool eliteReferenceOnly = result.exactFillRequired && !elite.allBagsFull;
        if (eliteReferenceOnly) {
            output << localize(L"提示：此参考分配未能让所有玩家恰好装满 100% 背包。\r\n");
        }
        appendTargetValues(elite.lootValue, true);
        output << localize(L"买家请求奖励：")
               << formatCurrency(elite.buyerDesignatedBonusPerPlayer)
               << L" / 人 × " << players << L" 人 = "
               << formatCurrency(elite.buyerDesignatedBonusValue) << L"\r\n";
        if (players >= 2) {
            output << localize(L"次要目标价值平分：") << formatCurrency(elite.lootValue) << L" ÷ "
                   << players << L" 人 = "
                   << formatShare(elite.lootShare) << L"\r\n";
        }
        output << localize(players >= 2 ? L"团队收益（精英奖励另计）：" : L"收益（精英奖励另计）：")
               << formatWithPrimary(elite.guaranteedTotalValue) << L"\r\n";
        appendPlayerPayouts(elite.guaranteedShare, eliteReferenceOnly);
        output << localize(L"潜在精英挑战奖励：") << formatCurrency(elite.bonusPerPlayer)
               << L" / 人 × " << players << L" 人 = "
               << formatCurrency(elite.teamBonusValue) << L"\r\n"
               << localize(players >= 2 ? L"参考最终团队所得（完成精英挑战时）：" :
                                          L"参考最终所得（完成精英挑战时）：")
               << formatWithPrimary(elite.referenceTotalValue) << L"\r\n";
        appendPlayerPayouts(elite.referenceShare, true);
        output << L"\r\n";
        if (elite.sameAsPrimaryPlan) {
            output << localize(L"拿取方案与上方确定收益最优方案相同，不再重复列出。\r\n");
        } else {
            appendPlanDetails(elite.players);
        }
    }

    if (result.excluded202Quantity > 0) {
        output << localize(L"\r\n提示：当前为单人游玩，已自动排除 ")
               << result.excluded202Quantity << localize(L" 件 202 展览室目标。");
    }
    output << localize(L"\r\n\r\n队长另计脱身载具报酬。");
    if (players >= 2) {
        output << localize(L"当前难度下每名队员另计 ") << formatCurrency(hard ? 200000 : 100000) << L"。";
    }
    SetWindowTextW(g_resultEdit, output.str().c_str());
}

std::wstring buildExportReport() {
    SYSTEMTIME localTime{};
    GetLocalTime(&localTime);

    std::wostringstream output;
    output << localize(L"科兹中心侦察清单与最优拿取方案") << L"\r\n"
           << localize(L"导出时间：")
           << std::setfill(L'0') << std::setw(4) << localTime.wYear << L"-"
           << std::setw(2) << localTime.wMonth << L"-"
           << std::setw(2) << localTime.wDay << L" "
           << std::setw(2) << localTime.wHour << L":"
           << std::setw(2) << localTime.wMinute << L":"
           << std::setw(2) << localTime.wSecond << L"\r\n"
           << localize(L"游玩人数：") << playerCount() << localize(L" 人") << L"\r\n"
           << localize(L"任务难度：")
           << localize(isHardDifficulty() ? L"困难" : L"简单")
           << L"\r\n\r\n"
           << L"============================================================\r\n"
           << localize(L"【次要目标侦察清单】") << L"\r\n"
           << localize(L"共 ") << g_inputs.size() << localize(L" 件物品") << L"\r\n\r\n";

    for (std::size_t i = 0; i < g_inputs.size(); ++i) {
        const auto& input = g_inputs[i];
        output << (i + 1) << L". "
               << (input.buyerDesignated ? localize(L"【买家指定】") : L"")
               << localizedTargetName(input.name) << L"［" << localize(input.location) << L"］\r\n"
               << L"   " << localize(L"价值：") << formatCurrency(input.unitValue)
               << L"    " << localize(L"背包占用：") << input.capacityPercent << L"%"
               << L"    " << localize(L"状态：")
               << localize(input.requiresMultiplayer && !isMultiplayer() ? L"已排除" : L"可参与")
               << L"\r\n";
    }

    output << L"\r\n============================================================\r\n"
           << localize(L"【最优拿取方案】") << L"\r\n\r\n"
           << getWindowText(g_resultEdit) << L"\r\n";
    return output.str();
}

std::optional<std::wstring> chooseExportDirectory() {
    IFileDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
    if (FAILED(result)) {
        showLocalizedMessage(L"无法打开目录选择窗口。", L"导出失败",
                             MB_OK | MB_ICONERROR);
        return std::nullopt;
    }

    DWORD options = 0;
    result = dialog->GetOptions(&options);
    if (SUCCEEDED(result)) {
        result = dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                    FOS_PATHMUSTEXIST);
    }
    if (SUCCEEDED(result)) {
        const auto title = localize(L"选择 TXT 导出目录");
        const auto confirmLabel = localize(L"导出到此文件夹");
        dialog->SetTitle(title.c_str());
        dialog->SetOkButtonLabel(confirmLabel.c_str());
        result = dialog->Show(g_mainWindow);
    }

    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        dialog->Release();
        return std::nullopt;
    }

    IShellItem* selectedFolder = nullptr;
    if (SUCCEEDED(result)) {
        result = dialog->GetResult(&selectedFolder);
    }

    PWSTR folderPath = nullptr;
    if (SUCCEEDED(result)) {
        result = selectedFolder->GetDisplayName(SIGDN_FILESYSPATH, &folderPath);
    }

    std::optional<std::wstring> directory;
    if (SUCCEEDED(result) && folderPath) {
        directory = folderPath;
    } else {
        showLocalizedMessage(L"无法读取所选目录。", L"导出失败",
                             MB_OK | MB_ICONERROR);
    }

    CoTaskMemFree(folderPath);
    if (selectedFolder) {
        selectedFolder->Release();
    }
    dialog->Release();
    return directory;
}

bool writeUtf8Report(const std::wstring& directory,
                     const std::wstring& report,
                     std::wstring& exportedPath,
                     DWORD& errorCode) {
    const int byteCount = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, report.data(), static_cast<int>(report.size()),
        nullptr, 0, nullptr, nullptr);
    if (byteCount <= 0) {
        errorCode = GetLastError();
        return false;
    }

    std::string utf8(static_cast<std::size_t>(byteCount), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, report.data(),
                            static_cast<int>(report.size()), utf8.data(), byteCount,
                            nullptr, nullptr) <= 0) {
        errorCode = GetLastError();
        return false;
    }

    SYSTEMTIME localTime{};
    GetLocalTime(&localTime);
    wchar_t timestamp[32]{};
    swprintf_s(timestamp, L"%04u%02u%02u_%02u%02u%02u",
               localTime.wYear, localTime.wMonth, localTime.wDay,
               localTime.wHour, localTime.wMinute, localTime.wSecond);

    std::wstring pathPrefix = directory;
    if (!pathPrefix.empty() && pathPrefix.back() != L'\\' && pathPrefix.back() != L'/') {
        pathPrefix.push_back(L'\\');
    }
    const auto baseName = localize(L"科兹中心侦察清单和最优拿取方案_") + timestamp;

    HANDLE file = INVALID_HANDLE_VALUE;
    for (int suffix = 0; suffix < 1000; ++suffix) {
        exportedPath = pathPrefix + baseName;
        if (suffix > 0) {
            exportedPath += L"_" + std::to_wstring(suffix + 1);
        }
        exportedPath += L".txt";
        file = CreateFileW(exportedPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) {
            break;
        }
    }

    if (file == INVALID_HANDLE_VALUE) {
        errorCode = GetLastError();
        return false;
    }

    constexpr unsigned char utf8Bom[] = {0xEF, 0xBB, 0xBF};
    DWORD written = 0;
    bool succeeded = WriteFile(file, utf8Bom, static_cast<DWORD>(sizeof(utf8Bom)),
                               &written, nullptr) != FALSE && written == sizeof(utf8Bom);
    if (succeeded) {
        succeeded = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()),
                              &written, nullptr) != FALSE && written == utf8.size();
    }
    if (!succeeded) {
        errorCode = GetLastError();
    }
    CloseHandle(file);

    if (!succeeded) {
        DeleteFileW(exportedPath.c_str());
    }
    return succeeded;
}

void exportReport() {
    if (g_inputs.empty() && !selectedPrimaryTarget()) {
        showLocalizedMessage(L"请先选择主要目标或录入次要目标，再导出清单和方案。", L"暂无可导出内容",
                             MB_OK | MB_ICONINFORMATION);
        return;
    }

    calculateAndDisplay();
    const auto directory = chooseExportDirectory();
    if (!directory) {
        return;
    }

    std::wstring exportedPath;
    DWORD errorCode = ERROR_SUCCESS;
    if (!writeUtf8Report(*directory, buildExportReport(), exportedPath, errorCode)) {
        const std::wstring message = L"无法写入 TXT 文件。\r\n\r\n错误代码：" +
                                     std::to_wstring(errorCode);
        showLocalizedMessage(message, L"导出失败", MB_OK | MB_ICONERROR);
        return;
    }

    const std::wstring message = L"侦察清单和最优拿取方案已导出：\r\n\r\n" + exportedPath;
    showLocalizedMessage(message, L"导出完成", MB_OK | MB_ICONINFORMATION);
}

void addCurrentTarget() {
    auto catalogIndex = selectedCatalogIndex();
    if (!catalogIndex) {
        showLocalizedMessage(L"请从快速搜索结果中选择一个目标。", L"缺少目标",
                             MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto& catalogItem = g_catalog[*catalogIndex];
    if (targetNameAlreadyAdded(catalogItem.name)) {
        showLocalizedMessage(
            L"该物品已在本次侦察清单中。同名物品无论位于普通区域还是 202 展览室，"
            L"每次任务都只能出现一次。",
            L"物品已添加", MB_OK | MB_ICONINFORMATION);
        rebuildTargetOptions();
        updateReferenceLabel();
        return;
    }
    std::int64_t value = 0;
    if (!parsePositiveInteger(getWindowText(g_valueEdit), value)) {
        showLocalizedMessage(L"请输入大于 0 的实际价值。可使用逗号，例如 127,500。",
                             L"价值无效", MB_OK | MB_ICONWARNING);
        SetFocus(g_valueEdit);
        return;
    }
    if (value < catalogItem.minValue || value > catalogItem.maxValue) {
        const std::wstring message =
            L"输入价值 " + formatCurrency(value) + L" 不在表格参考区间 " +
            formatCurrency(catalogItem.minValue) + L" – " + formatCurrency(catalogItem.maxValue) +
            L" 内。\r\n\r\n实际侦察值优先，是否仍然加入？";
        if (showLocalizedMessage(message, L"确认实际价值",
                                 MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
            return;
        }
    }

    const bool buyerDesignated = Button_GetCheck(g_designatedCheck) == BST_CHECKED;
    g_inputs.push_back({catalogItem.name, catalogItem.location, catalogItem.capacityPercent,
                        value, 1, catalogItem.requiresMultiplayer,
                        buyerDesignated});
    Button_SetCheck(g_designatedCheck, BST_UNCHECKED);
    rebuildTargetOptions();
    updateReferenceLabel();
    refreshListView();
    calculateAndDisplay();
    PostMessageW(g_mainWindow, kRefreshTargetOptionsMessage, 0, 0);
}

void removeSelectedTargets() {
    std::vector<int> selected;
    int item = -1;
    while ((item = ListView_GetNextItem(g_lootList, item, LVNI_SELECTED)) != -1) {
        selected.push_back(item);
    }
    if (selected.empty()) {
        showLocalizedMessage(L"请先在清单中选中要移除的行。", L"未选择目标",
                             MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::sort(selected.rbegin(), selected.rend());
    for (const int index : selected) {
        if (index >= 0 && static_cast<std::size_t>(index) < g_inputs.size()) {
            g_inputs.erase(g_inputs.begin() + index);
        }
    }
    rebuildTargetOptions();
    updateReferenceLabel();
    refreshListView();
    calculateAndDisplay();
    PostMessageW(g_mainWindow, kRefreshTargetOptionsMessage, 0, 0);
}

void layoutControls(int width, int height) {
    constexpr int margin = 24;
    const int contentWidth = std::max(760, width - margin * 2);
    const int comboWidth = std::max(320, contentWidth - 555);
    const int listTop = 294;
    const int available = std::max(390, height - listTop - margin);
    const int listGroupHeight = std::max(198, available * 48 / 100);
    const int listGroupBottom = listTop + listGroupHeight;
    const int footerTop = listGroupBottom - 51;
    constexpr int listFooterGap = 8;
    const int listViewTop = listTop + 28;
    const int listViewHeight = std::max(80, footerTop - listFooterGap - listViewTop);
    const int resultTop = listTop + listGroupHeight + 12;
    const int resultHeight = std::max(125, height - resultTop - margin);

    struct ControlPlacement {
        HWND window;
        int x;
        int y;
        int width;
        int height;
    };
    const std::array<ControlPlacement, 29> placements{{
        {g_titleLabel, margin, 15, contentWidth - 515, 40},
        {g_subtitleLabel, margin, 58, contentWidth - 515, 28},
        {g_languageLabel, width - margin - 500, 29, 90, 30},
        {g_languageCombo, width - margin - 405, 24, 130, 180},
        {g_playerCountLabel, width - margin - 265, 29, 85, 30},
        {g_playerCountCombo, width - margin - 175, 24, 175, 180},

        {g_inputGroup, margin, 98, contentWidth, 184},
        {g_difficultyLabel, margin + 18, 130, 80, 30},
        {g_difficultyCombo, margin + 103, 125, 270, 180},
        {g_primaryTargetLabel, margin + 395, 130, 80, 30},
        {g_primaryTargetCombo, margin + 480, 125, 220, 350},
        {g_weeklyFirstCheck, margin + 715, 123, 120, 34},
        {g_retainPrimaryCheck, margin + 850, 123, 145, 34},
        {g_targetLabel, margin + 18, 173, comboWidth, 25},
        {g_targetCombo, margin + 18, 199, comboWidth, 330},
        {g_valueLabel, margin + 30 + comboWidth, 173, 150, 25},
        {g_valueEdit, margin + 30 + comboWidth, 199, 150, 34},
        {g_designatedCheck, margin + 192 + comboWidth, 199, 160, 34},
        {g_addButton, margin + 362 + comboWidth, 197, 145, 38},
        {g_referenceLabel, margin + 18, 243, contentWidth - 36, 32},

        {g_listGroup, margin, listTop, contentWidth, listGroupHeight},
        {g_lootList, margin + 14, listViewTop, contentWidth - 28, listViewHeight},
        {g_statusLabel, margin + 18, footerTop, 465, 36},
        {g_removeButton, width - margin - 525, footerTop, 120, 36},
        {g_clearButton, width - margin - 395, footerTop, 110, 36},
        {g_calculateButton, width - margin - 275, footerTop, 145, 36},
        {g_exportButton, width - margin - 120, footerTop, 120, 36},

        {g_resultGroup, margin, resultTop, contentWidth, resultHeight},
        {g_resultEdit, margin + 14, resultTop + 27, contentWidth - 28, resultHeight - 37},
    }};

    HDWP deferred = BeginDeferWindowPos(static_cast<int>(placements.size()));
    bool layoutSucceeded = deferred != nullptr;
    if (layoutSucceeded) {
        for (const auto& placement : placements) {
            deferred = DeferWindowPos(
                deferred, placement.window, nullptr,
                placement.x, placement.y, placement.width, placement.height,
                SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER);
            if (!deferred) {
                layoutSucceeded = false;
                break;
            }
        }
    }
    if (layoutSucceeded) {
        layoutSucceeded = EndDeferWindowPos(deferred) != FALSE;
    }
    if (!layoutSucceeded) {
        for (const auto& placement : placements) {
            MoveWindow(placement.window, placement.x, placement.y,
                       placement.width, placement.height, FALSE);
        }
    }

    if (g_lootList) {
        const int listWidth = std::max(
            760, contentWidth - 32 - GetSystemMetrics(SM_CXVSCROLL));
        constexpr int capacityWidth = 105;
        constexpr int designatedWidth = 110;
        constexpr int statusWidth = 100;
        const int flexibleWidth = listWidth - capacityWidth - designatedWidth - statusWidth;
        const int targetWidth = flexibleWidth * 52 / 100;
        const int locationWidth = flexibleWidth * 25 / 100;
        const int valueWidth = flexibleWidth - targetWidth - locationWidth;

        ListView_SetColumnWidth(g_lootList, 0, targetWidth);
        ListView_SetColumnWidth(g_lootList, 1, locationWidth);
        ListView_SetColumnWidth(g_lootList, 2, valueWidth);
        ListView_SetColumnWidth(g_lootList, 3, capacityWidth);
        ListView_SetColumnWidth(g_lootList, 4, designatedWidth);
        ListView_SetColumnWidth(g_lootList, 5, statusWidth);
    }

    // Group boxes are transparent siblings, so repaint the complete parent and
    // all children after an atomic resize. This clears pixels exposed by controls
    // that became smaller instead of leaving their old rows or text behind.
    RedrawWindow(g_mainWindow, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void createUi() {
    g_titleLabel = makeControl(0, L"STATIC", L"科兹中心目标价值计算器", SS_LEFT, 0);
    g_subtitleLabel = makeControl(0, L"STATIC",
        L"按侦察价值计算拿取方案与总收益。", SS_LEFT, 0);
    g_languageLabel = makeControl(0, L"STATIC", L"界面语言", SS_LEFT, 0);
    g_languageCombo = makeControl(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
        CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IDC_LANGUAGE);
    ComboBox_AddString(g_languageCombo, L"简体中文");
    ComboBox_AddString(g_languageCombo, L"繁體中文");
    ComboBox_SetCurSel(g_languageCombo, 0);
    g_playerCountLabel = makeControl(0, L"STATIC", L"游玩人数", SS_LEFT, 0);
    g_playerCountCombo = makeControl(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
        CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IDC_PLAYER_COUNT);

    g_inputGroup = makeControl(0, L"BUTTON", L"1. 录入主要与次要目标",
                               BS_GROUPBOX | WS_CLIPSIBLINGS, 0);
    g_difficultyLabel = makeControl(0, L"STATIC", L"任务难度", SS_LEFT, 0);
    g_difficultyCombo = makeControl(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
        CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IDC_DIFFICULTY);
    g_primaryTargetLabel = makeControl(0, L"STATIC", L"主要目标", SS_LEFT, 0);
    g_primaryTargetCombo = makeControl(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
        CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IDC_PRIMARY_TARGET);
    g_weeklyFirstCheck = makeControl(0, L"BUTTON", L"每周首次",
        BS_AUTOCHECKBOX | WS_TABSTOP, IDC_WEEKLY_FIRST);
    g_retainPrimaryCheck = makeControl(0, L"BUTTON", L"保留主要目标",
        BS_AUTOCHECKBOX | WS_TABSTOP, IDC_RETAIN_PRIMARY);
    g_targetLabel = makeControl(0, L"STATIC", L"次要目标与地点", SS_LEFT, 0);
    g_valueLabel = makeControl(0, L"STATIC", L"实际价值（$）", SS_LEFT, 0);
    g_targetCombo = makeControl(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
                                CBS_DROPDOWN | CBS_HASSTRINGS | CBS_AUTOHSCROLL |
                                    WS_VSCROLL | WS_TABSTOP,
                                IDC_TARGET_COMBO);
    g_valueEdit = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
                              IDC_VALUE_EDIT);
    g_designatedCheck = makeControl(0, L"BUTTON", L"买家指定目标",
                                    BS_AUTOCHECKBOX | WS_TABSTOP, IDC_DESIGNATED);
    g_addButton = makeControl(0, L"BUTTON", L"加入清单", BS_PUSHBUTTON | WS_TABSTOP,
                              IDC_ADD_BUTTON);
    g_referenceLabel = makeControl(0, L"STATIC", L"请选择目标。实际价值以侦察结果为准。",
                                   SS_LEFT, IDC_REFERENCE_LABEL);

    g_listGroup = makeControl(0, L"BUTTON", L"2. 次要目标侦察清单",
                              BS_GROUPBOX | WS_CLIPSIBLINGS, 0);
    g_lootList = makeControl(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                             LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | WS_TABSTOP,
                             IDC_LOOT_LIST);
    ListView_SetExtendedListViewStyle(g_lootList,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES | LVS_EX_LABELTIP);
    SetWindowTheme(g_lootList, L"Explorer", nullptr);
    const wchar_t* columns[] = {
        L"目标", L"地点", L"价值", L"背包占用", L"买家指定", L"状态"};
    for (int i = 0; i < 6; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.pszText = const_cast<wchar_t*>(columns[i]);
        column.cx = 120;
        column.fmt = (i >= 2 && i <= 3) ? LVCFMT_RIGHT : LVCFMT_LEFT;
        ListView_InsertColumn(g_lootList, i, &column);
    }
    g_statusLabel = makeControl(0, L"STATIC", L"已录入 0 件物品；买家指定 0 件",
                                SS_LEFT | SS_CENTERIMAGE, IDC_STATUS_LABEL);
    g_removeButton = makeControl(0, L"BUTTON", L"移除选中", BS_PUSHBUTTON | WS_TABSTOP,
                                 IDC_REMOVE_BUTTON);
    g_clearButton = makeControl(0, L"BUTTON", L"清空清单", BS_PUSHBUTTON | WS_TABSTOP,
                                IDC_CLEAR_BUTTON);
    g_calculateButton = makeControl(0, L"BUTTON", L"计算最优方案",
                                    BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_CALCULATE_BUTTON);
    g_exportButton = makeControl(0, L"BUTTON", L"导出 TXT",
                                 BS_PUSHBUTTON | WS_TABSTOP, IDC_EXPORT_BUTTON);

    g_resultGroup = makeControl(0, L"BUTTON", L"3. 最优拿取方案",
                                BS_GROUPBOX | WS_CLIPSIBLINGS, 0);
    g_resultEdit = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, IDC_RESULT_EDIT);

    setFont(g_titleLabel, g_titleFont);
    const HWND controls[] = {
        g_subtitleLabel, g_languageLabel, g_languageCombo,
        g_playerCountLabel, g_playerCountCombo, g_inputGroup,
        g_difficultyLabel, g_difficultyCombo, g_primaryTargetLabel, g_primaryTargetCombo,
        g_weeklyFirstCheck, g_retainPrimaryCheck,
        g_targetLabel, g_valueLabel,
        g_targetCombo, g_valueEdit, g_designatedCheck,
        g_addButton,
        g_referenceLabel, g_listGroup, g_lootList, g_statusLabel, g_removeButton,
        g_clearButton, g_calculateButton, g_exportButton, g_resultGroup, g_resultEdit};
    for (const HWND control : controls) {
        setFont(control);
    }
    setFont(ListView_GetHeader(g_lootList));

    // A group box is a visual sibling, not the parent of the controls inside it.
    // Keep all three frames behind the interactive controls so sibling clipping
    // cannot hide them during a resize repaint.
    SetWindowPos(g_inputGroup, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_listGroup, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_resultGroup, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    refreshLanguageUi();
}

void refreshLanguageUi() {
    const auto valueBeforeRefresh = getWindowText(g_valueEdit);
    setLocalizedText(g_mainWindow, L"科兹中心目标价值计算器");
    setLocalizedText(g_titleLabel, L"科兹中心目标价值计算器");
    setLocalizedText(g_subtitleLabel, L"按侦察价值计算拿取方案与总收益。");
    setLocalizedText(g_languageLabel, L"界面语言");
    setLocalizedText(g_playerCountLabel, L"游玩人数");
    setLocalizedText(g_inputGroup, L"1. 录入主要与次要目标");
    setLocalizedText(g_primaryTargetLabel, L"主要目标");
    setLocalizedText(g_weeklyFirstCheck, L"每周首次");
    setLocalizedText(g_retainPrimaryCheck, L"保留主要目标");
    setLocalizedText(g_targetLabel, L"次要目标与地点（可输入关键字）");
    setLocalizedText(g_valueLabel, L"实际价值（$）");
    setLocalizedText(g_designatedCheck, L"买家指定目标");
    setLocalizedText(g_addButton, L"加入清单");
    setLocalizedText(g_difficultyLabel, L"任务难度");
    setLocalizedText(g_listGroup, L"2. 次要目标侦察清单");
    setLocalizedText(g_removeButton, L"移除选中");
    setLocalizedText(g_clearButton, L"清空清单");
    setLocalizedText(g_calculateButton, L"计算最优方案");
    setLocalizedText(g_exportButton, L"导出 TXT");
    setLocalizedText(g_resultGroup, L"3. 最优拿取方案");

    rebuildPlayerCountOptions();
    rebuildDifficultyOptions();
    rebuildPrimaryTargetOptions();
    rebuildTargetOptions();
    updateListColumnHeaders();
    updateReferenceLabel();
    if (g_uiInitialized) {
        SetWindowTextW(g_valueEdit, valueBeforeRefresh.c_str());
    }
    refreshListView();
    calculateAndDisplay();
    g_uiInitialized = true;
}

LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        g_mainWindow = window;
        createUi();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = 1080;
        info->ptMinTrackSize.y = 740;
        return 0;
    }
    case WM_SIZE:
        layoutControls(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case kRefreshTargetOptionsMessage:
        g_targetFilterText.clear();
        populateTargetOptions(L"", std::nullopt, true);
        updateReferenceLabel();
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        if (id == IDC_LANGUAGE && notification == CBN_SELCHANGE) {
            g_traditionalChinese = ComboBox_GetCurSel(g_languageCombo) == 1;
            refreshLanguageUi();
            return 0;
        }
        if (id == IDC_TARGET_COMBO) {
            if (notification == CBN_EDITCHANGE) {
                filterTargetOptionsFromEdit();
                return 0;
            }
            if (notification == CBN_SELCHANGE) {
                g_targetFilterText.clear();
                updateReferenceLabel();
                return 0;
            }
            if (notification == CBN_CLOSEUP && !selectedCatalogIndex() &&
                ComboBox_GetCount(g_targetCombo) == 1) {
                ComboBox_SetCurSel(g_targetCombo, 0);
                g_targetFilterText.clear();
                updateReferenceLabel();
                return 0;
            }
        }
        if (id == IDC_PLAYER_COUNT && notification == CBN_SELCHANGE) {
            updateReferenceLabel();
            refreshListView();
            calculateAndDisplay();
            return 0;
        }
        if (id == IDC_DIFFICULTY && notification == CBN_SELCHANGE) {
            calculateAndDisplay();
            return 0;
        }
        if (id == IDC_PRIMARY_TARGET && notification == CBN_SELCHANGE) {
            updatePrimaryTargetControls();
            calculateAndDisplay();
            return 0;
        }
        if ((id == IDC_WEEKLY_FIRST || id == IDC_RETAIN_PRIMARY) && notification == BN_CLICKED) {
            calculateAndDisplay();
            return 0;
        }
        if (id == IDC_ADD_BUTTON && notification == BN_CLICKED) {
            addCurrentTarget();
            return 0;
        }
        if (id == IDC_REMOVE_BUTTON && notification == BN_CLICKED) {
            removeSelectedTargets();
            return 0;
        }
        if (id == IDC_CLEAR_BUTTON && notification == BN_CLICKED) {
            g_inputs.clear();
            rebuildTargetOptions();
            updateReferenceLabel();
            refreshListView();
            calculateAndDisplay();
            PostMessageW(window, kRefreshTargetOptionsMessage, 0, 0);
            return 0;
        }
        if (id == IDC_CALCULATE_BUTTON && notification == BN_CLICKED) {
            calculateAndDisplay();
            return 0;
        }
        if (id == IDC_EXPORT_BUTTON && notification == BN_CLICKED) {
            exportReport();
            return 0;
        }
        break;
    }
    case WM_CTLCOLORSTATIC: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, control == g_subtitleLabel || control == g_referenceLabel ||
                             control == g_statusLabel ? kMutedColor : kTextColor);
        return reinterpret_cast<LRESULT>(g_backgroundBrush);
    }
    case WM_ERASEBKGND: {
        RECT rect{};
        GetClientRect(window, &rect);
        FillRect(reinterpret_cast<HDC>(wParam), &rect, g_backgroundBrush);
        return 1;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;
    SetProcessDPIAware();
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                       COINIT_DISABLE_OLE1DDE);
    const bool uninitializeCom = SUCCEEDED(comResult);

    INITCOMMONCONTROLSEX commonControls{sizeof(commonControls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&commonControls);

    g_backgroundBrush = CreateSolidBrush(RGB(247, 250, 249));
    g_font = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_titleFont = CreateFontW(-32, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    buildCatalog();

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = windowProcedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hbrBackground = g_backgroundBrush;
    windowClass.lpszClassName = kWindowClass;
    windowClass.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    if (!RegisterClassExW(&windowClass)) {
        return 1;
    }

    const HWND window = CreateWindowExW(0, kWindowClass, L"科兹中心目标价值计算器",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 880,
        nullptr, nullptr, instance, nullptr);
    if (!window) {
        return 1;
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    DeleteObject(g_titleFont);
    DeleteObject(g_font);
    DeleteObject(g_backgroundBrush);
    if (uninitializeCom) {
        CoUninitialize();
    }
    return static_cast<int>(message.wParam);
}
