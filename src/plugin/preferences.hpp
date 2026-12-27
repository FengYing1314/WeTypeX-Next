#pragma once

#include "../common/device_functions.hpp"
#include "../common/preferences.hpp"
#include "config.hpp"
#include <algorithm>

namespace wetype_config {
// 偏好文件与引擎请求共用键名。发送给引擎的字段显式列出，前端开关留在本地。
struct InputSwitch {
  const char *key;
  Option<bool> InputConfig::*option;
  bool engine;
};
inline constexpr InputSwitch inputSwitches[] = {
    {"wubi_pinyin", &InputConfig::wubiPinyin, true},
    {"wubi_unique_commit", &InputConfig::wubiUniqueCommit, true},
    {"wubi_next_commit", &InputConfig::wubiNextCommit, true},
    {"wubi_wildcard_comment", &InputConfig::wubiWildcardComment, true},
    {"smart_input", &InputConfig::smartInput, true},
    {"english_completion", &InputConfig::englishCompletion, false},
    {"english_enter_commit", &InputConfig::englishEnterCommit, false},
    {"emoji_recommend", &InputConfig::emojiRecommend, true},
    {"wechat_emoji", &InputConfig::wechatEmoji, true},
    {"normal_emoji", &InputConfig::normalEmoji, true},
    {"kaomoji", &InputConfig::kaomoji, true},
    {"large_emoji", &InputConfig::largeEmoji, true},
    {"symbol_emoji", &InputConfig::symbolEmoji, true},
    {"chinese_punctuation", &InputConfig::chinesePunctuation, false},
    {"remember_punctuation", &InputConfig::rememberPunctuation, false},
    {"slash_punctuation", &InputConfig::slashPunctuation, false},
    {"symbol_auto_change", &InputConfig::symbolAutoChange, false},
    {"decimal_before_space", &InputConfig::decimalBeforeSpace, false},
    {"symbol_auto_pair", &InputConfig::symbolAutoPair, false},
    {"address_digit_candidates", &InputConfig::addressDigitCandidates, false},
    {"cloud_candidates", &InputConfig::cloudCandidates, true},
    {"standalone", &InputConfig::standalone, false},
    {"fuzzy_nl", &InputConfig::fuzzyNl, true},
    {"fuzzy_rl", &InputConfig::fuzzyRl, true},
    {"fuzzy_hf", &InputConfig::fuzzyHf, true},
    {"fuzzy_gk", &InputConfig::fuzzyGk, true},
    {"fuzzy_an_ang", &InputConfig::fuzzyAnAng, true},
    {"fuzzy_ian_iang", &InputConfig::fuzzyIanIang, true},
    {"fuzzy_uan_uang", &InputConfig::fuzzyUanUang, true},
    {"fuzzy_c_ch", &InputConfig::fuzzyCCh, true},
    {"fuzzy_s_sh", &InputConfig::fuzzySSh, true},
    {"fuzzy_z_zh", &InputConfig::fuzzyZZh, true},
    {"fuzzy_hui_fei", &InputConfig::fuzzyHuiFei, true},
    {"fuzzy_en_eng", &InputConfig::fuzzyEnEng, true},
    {"fuzzy_in_ing", &InputConfig::fuzzyInIng, true},
    {"fuzzy_on_ong", &InputConfig::fuzzyOnOng, true},
    {"fuzzy_huang_wang", &InputConfig::fuzzyHuangWang, true},
    {"fuzzy_un_ong", &InputConfig::fuzzyUnOng, true},
    {"fuzzy_un_iong", &InputConfig::fuzzyUnIong, true},
    {"fuzzy_an_ai", &InputConfig::fuzzyAnAi, true},
    {"fuzzy_eng_ong", &InputConfig::fuzzyEngOng, true},
};

inline void engineOptions(json_object *request, const WeTypeConfig &config,
                          bool wechat) {
  const auto &inputConfig = *config.input;
  for (const auto &field : inputSwitches) {
    if (!field.engine)
      continue;
    const auto option = field.option;
    const bool clientOnly = option == &InputConfig::wechatEmoji ||
                            option == &InputConfig::largeEmoji;
    const bool enabled = bool(*(inputConfig.*option)) && (!clientOnly || wechat);
    wire::put(request, field.key, enabled &&
        (option != &InputConfig::cloudCandidates || !*inputConfig.standalone));
  }
  wire::put(request, "keyboard",
            int64_t(*inputConfig.mode == InputMode::Wubi ? 5 : 0));
  static const int doubleSchemes[] = {5, 1, 2, 3, 4, 6, 7};
  wire::put(request, "double_scheme",
            int64_t(*inputConfig.mode == InputMode::DoublePinyin
                        ? doubleSchemes[int(*inputConfig.doublePinyin)]
                        : 0));
  wire::put(request, "wubi_solution", int64_t(*inputConfig.wubi));
  wire::put(request, "v_mode",
            bool(*config.shortcuts->vMode) &&
                *inputConfig.mode != InputMode::Wubi);
}
// 使用引擎实际接收的选项决定会话是否仍适用。开启微信分支比较，避免
// 漏掉仅在特定应用中发送的开关。单机模式另行决定进程的网络隔离。
inline bool sameEngineSettings(const WeTypeConfig &before, const WeTypeConfig &after) {
  if (*before.input->standalone != *after.input->standalone)
    return false;
  auto oldOptions = wire::object(), newOptions = wire::object();
  engineOptions(oldOptions.get(), before, true);
  engineOptions(newOptions.get(), after, true);
  return json_object_equal(oldOptions.get(), newOptions.get());
}

inline int deviceMask(const WeTypeConfig &config) {
  const auto &devices = *config.devices;
  return (*devices.clipboardSync ? wetype::clipboardSync.bit : 0) |
         (*devices.phraseSync ? wetype::phraseSync.bit : 0) |
         (*devices.dictionarySync ? wetype::dictionarySync.bit : 0);
}

inline void showDeviceMask(WeTypeConfig &config, int mask) {
  auto *devices = config.devices.mutableValue();
  devices->clipboardSync.setValue(mask & wetype::clipboardSync.bit);
  devices->dictionarySync.setValue(mask & wetype::dictionarySync.bit);
  devices->phraseSync.setValue(mask & wetype::phraseSync.bit);
}

inline void loadDevicePreferences(WeTypeConfig &config, json_object *settings) {
  auto *devices = config.devices.mutableValue();
  devices->clipboardSync.setValue(
      json_object_get_boolean(wire::get(settings, wetype::clipboardSync.key)));
  devices->dictionarySync.setValue(
      json_object_get_boolean(wire::get(settings, wetype::dictionarySync.key)));
  devices->phraseSync.setValue(
      json_object_get_boolean(wire::get(settings, wetype::phraseSync.key)));
}
inline void loadPreferences(WeTypeConfig &config, json_object *settings) {
  auto boolSetting = [&](const char *name, bool fallback) {
    auto *value = wire::get(settings, name);
    return value ? bool(json_object_get_boolean(value)) : fallback;
  };
  auto *input = config.input.mutableValue();
  for (const auto &field : inputSwitches) {
    auto &option = input->*field.option;
    if (auto *value = wire::get(settings, field.key))
      option.setValue(json_object_get_boolean(value));
    else
      option.reset();
  }
  auto mode = wire::str(settings, "input_mode");
  input->mode.setValue(
      (mode == "wubi" ||
       (mode.empty() && wire::number(settings, "keyboard") == 5))
          ? InputMode::Wubi
      : mode == "double_pinyin" ? InputMode::DoublePinyin
                                : InputMode::Pinyin);
  input->wubi.setValue(static_cast<WubiScheme>(
      std::clamp(int(wire::number(settings, "wubi_solution", 0)), 0, 2)));
  input->doublePinyin.setValue(static_cast<DoublePinyinScheme>(std::clamp(
      int(wire::number(settings, "double_pinyin_scheme", 0)), 0, 6)));
  input->defaultLanguage.setValue(wire::str(settings, "default_language") ==
                                          "english"
                                      ? DefaultLanguage::English
                                      : DefaultLanguage::Chinese);
  auto *phrases = config.phrases.mutableValue();
  phrases->clipboard.setValue(boolSetting("clipboard_enabled", false));
  auto *appearance = config.appearance.mutableValue();
  appearance->pageSize.setValue(
      std::clamp(int(wire::number(settings, "page_size", 5)), 3, 9));
  appearance->candidateSize.setValue(
      std::clamp(int(wire::number(settings, "candidate_size", 13)), 10, 18));
  appearance->vertical.setValue(boolSetting("vertical", false));
  appearance->autoSpace.setValue(boolSetting("auto_space", false));
  appearance->autoSpaceEnglish.setValue(
      boolSetting("auto_space_english", true));
  appearance->autoSpaceDigit.setValue(boolSetting("auto_space_digit", true));
  appearance->preeditPosition.setValue(
      wire::str(settings, "preedit_position") == "candidate"
          ? PreeditPosition::Candidate
          : PreeditPosition::Client);
  appearance->labelStyle.setValue(
      wire::str(settings, "candidate_label_style") == "fcitx"
          ? CandidateLabelStyle::Fcitx
          : CandidateLabelStyle::WeType);
  appearance->theme.setValue(static_cast<ThemeMode>(
      std::clamp(int(wire::number(settings, "theme_mode", 0)), 0, 2)));
  loadDevicePreferences(config, settings);
  auto *voice = config.voice.mutableValue();
  voice->launchShortcut.setValue(boolSetting("voice_launch_shortcut", true));
  voice->holdShortcut.setValue(boolSetting("voice_hold_shortcut", true));
  voice->smartPolish.setValue(boolSetting("voice_smart_polish", true));
  voice->copyToClipboard.setValue(boolSetting("voice_copy_to_clipboard", true));
  voice->showPanel.setValue(boolSetting("voice_show_panel", true));
  voice->showOverlay.setValue(boolSetting("voice_show_overlay", false));
  voice->inlinePreedit.setValue(boolSetting("voice_inline_preedit", true));
  auto stringSetting = [&](const char *name, const char *fallback) {
    auto value = wire::str(settings, name);
    return value.empty() ? std::string(fallback) : value;
  };
  auto voiceKeys = [&](const char *name, const char *fallback) {
    auto keys = Key::keyListFromString(wire::get(settings, name)
                                           ? wire::str(settings, name)
                                           : std::string(fallback));
    for (auto &key : keys)
      key = key.normalize();
    return keys;
  };
  voice->launchKey.setValue(
      voiceKeys("voice_launch_key", "Control+Super+Shift_L"));
  voice->holdKey.setValue(voiceKeys("voice_hold_key", "Control+Super_L"));
  voice->provider.setValue(wire::str(settings, "voice_provider") == "local"
                               ? VoiceProviderMode::Local
                               : VoiceProviderMode::Original);
  voice->localModel.setValue(
      wire::str(settings, "local_voice_model", "wetype"));
  voice->microphone.setValue(stringSetting("voice_microphone", "自动检测"));
  const auto voicePunctuation = stringSetting("voice_punctuation", "智能标点");
  voice->punctuation.setValue(
      voicePunctuation == "添加完整标点"   ? VoicePunctuationMode::Full
      : voicePunctuation == "句末不加句号" ? VoicePunctuationMode::NoPeriod
      : voicePunctuation == "空格替换标点" ? VoicePunctuationMode::Spaces
                                           : VoicePunctuationMode::Smart);
  auto *shortcuts = config.shortcuts.mutableValue();
  shortcuts->shiftSwitch.setValue(boolSetting("shift_switch", true));
  shortcuts->ctrlSwitch.setValue(boolSetting("ctrl_switch", false));
  shortcuts->aiAssistant.setValue(boolSetting("ai_assistant", true));
  shortcuts->vMode.setValue(boolSetting("v_mode", true));
  shortcuts->halfFull.setValue(boolSetting("half_full_switch", false));
  shortcuts->punctuationSwitch.setValue(
      boolSetting("punctuation_switch", true));
  shortcuts->traditionalSwitch.setValue(
      boolSetting("traditional_switch", false));
  shortcuts->pageMinusEqual.setValue(boolSetting("page_minus_equal", true));
  shortcuts->pageBrackets.setValue(boolSetting("page_brackets", true));
  shortcuts->candidateEdgeCharacter.setValue(
      boolSetting("candidate_edge_character", false));
  shortcuts->pageCommaPeriod.setValue(boolSetting("page_comma_period", false));
  shortcuts->pageShiftTab.setValue(boolSetting("page_shift_tab", false));
  shortcuts->selectSemicolonQuote.setValue(
      boolSetting("select_semicolon_quote", false));
  shortcuts->selectCtrl.setValue(boolSetting("select_ctrl", false));
  auto loadKeys = [&](auto &option, const char *name) {
    auto *value = wire::get(settings, name);
    if (value && json_object_is_type(value, json_type_string))
      option.setValue(Key::keyListFromString(wire::str(settings, name)));
    else
      option.reset();
    auto keys = *option;
    for (auto &key : keys)
      key = key.normalize();
    option.setValue(std::move(keys));
  };
  loadKeys(shortcuts->languageSwitchKeys, "language_switch_keys");
  loadKeys(shortcuts->aiAssistantKeys, "ai_assistant_keys");
  loadKeys(shortcuts->vModeKeys, "v_mode_keys");
  loadKeys(shortcuts->halfFullKeys, "half_full_keys");
  loadKeys(shortcuts->punctuationSwitchKeys, "punctuation_switch_keys");
  loadKeys(shortcuts->traditionalSwitchKeys, "traditional_switch_keys");
  loadKeys(shortcuts->previousPageKeys, "previous_page_keys");
  loadKeys(shortcuts->nextPageKeys, "next_page_keys");
  loadKeys(shortcuts->secondCandidateKeys, "second_candidate_keys");
  loadKeys(shortcuts->thirdCandidateKeys, "third_candidate_keys");
  config.update.mutableValue()->autoUpdate.setValue(
      boolSetting("auto_update", true));
}

inline wire::Json serializePreferences(const WeTypeConfig &config) {
  auto json = wire::object();
  for (const auto &field : inputSwitches)
    wire::put(json.get(), field.key, bool(*((*config.input).*field.option)));
  const auto &input = *config.input;
  auto mode = *input.mode == InputMode::Wubi           ? "wubi"
              : *input.mode == InputMode::DoublePinyin ? "double_pinyin"
                                                       : "pinyin";
  wire::put(json.get(), "input_mode", std::string(mode));
  wire::put(json.get(), "keyboard",
            int64_t(*input.mode == InputMode::Wubi ? 5 : 0));
  wire::put(json.get(), "wubi_solution", int64_t(*input.wubi));
  wire::put(json.get(), "double_pinyin_scheme", int64_t(*input.doublePinyin));
  wire::put(json.get(), "default_language",
            std::string(*input.defaultLanguage == DefaultLanguage::English
                            ? "english"
                            : "chinese"));
  const auto &appearance = *config.appearance;
  wire::put(json.get(), "page_size", int64_t(*appearance.pageSize));
  wire::put(json.get(), "vertical", bool(*appearance.vertical));
  wire::put(json.get(), "auto_space", bool(*appearance.autoSpace));
  wire::put(json.get(), "auto_space_english",
            bool(*appearance.autoSpaceEnglish));
  wire::put(json.get(), "auto_space_digit", bool(*appearance.autoSpaceDigit));
  wire::put(
      json.get(), "preedit_position",
      std::string(*appearance.preeditPosition == PreeditPosition::Candidate
                      ? "candidate"
                      : "client"));
  wire::put(json.get(), "candidate_label_style",
            std::string(*appearance.labelStyle == CandidateLabelStyle::Fcitx
                            ? "fcitx"
                            : "wetype"));
  if (WETYPE_ENABLE_THEME) {
    wire::put(json.get(), "candidate_size", int64_t(*appearance.candidateSize));
    wire::put(json.get(), "theme_mode", int64_t(*appearance.theme));
  }
  wire::put(json.get(), "clipboard_enabled",
            bool(config.phrases->clipboard.value()));
#if WETYPE_ENABLE_VOICE
  const auto &voice = *config.voice;
  wire::put(json.get(), "voice_provider",
            std::string(*voice.provider == VoiceProviderMode::Local
                            ? "local"
                            : "original"));
  wire::put(json.get(), "local_voice_model", *voice.localModel);
  wire::put(json.get(), "voice_launch_shortcut", bool(*voice.launchShortcut));
  wire::put(json.get(), "voice_hold_shortcut", bool(*voice.holdShortcut));
  wire::put(json.get(), "voice_smart_polish", bool(*voice.smartPolish));
  wire::put(json.get(), "voice_copy_to_clipboard",
            bool(*voice.copyToClipboard));
  wire::put(json.get(), "voice_show_panel", bool(*voice.showPanel));
  wire::put(json.get(), "voice_show_overlay", bool(*voice.showOverlay));
  wire::put(json.get(), "voice_inline_preedit", bool(*voice.inlinePreedit));
  wire::put(json.get(), "voice_launch_key",
            Key::keyListToString(*voice.launchKey));
  wire::put(json.get(), "voice_hold_key", Key::keyListToString(*voice.holdKey));
  wire::put(json.get(), "voice_microphone", *voice.microphone);
  const char *punctuation =
      *voice.punctuation == VoicePunctuationMode::Full       ? "添加完整标点"
      : *voice.punctuation == VoicePunctuationMode::NoPeriod ? "句末不加句号"
      : *voice.punctuation == VoicePunctuationMode::Spaces   ? "空格替换标点"
                                                             : "智能标点";
  wire::put(json.get(), "voice_punctuation", std::string(punctuation));
#endif
  const auto &shortcuts = *config.shortcuts;
  wire::put(json.get(), "shift_switch", bool(*shortcuts.shiftSwitch));
  wire::put(json.get(), "ctrl_switch", bool(*shortcuts.ctrlSwitch));
#if WETYPE_ENABLE_AI
  wire::put(json.get(), "ai_assistant", bool(*shortcuts.aiAssistant));
#endif
  wire::put(json.get(), "v_mode", bool(*shortcuts.vMode));
  wire::put(json.get(), "half_full_switch", bool(*shortcuts.halfFull));
  wire::put(json.get(), "punctuation_switch",
            bool(*shortcuts.punctuationSwitch));
  wire::put(json.get(), "traditional_switch",
            bool(*shortcuts.traditionalSwitch));
  wire::put(json.get(), "page_minus_equal", bool(*shortcuts.pageMinusEqual));
  wire::put(json.get(), "page_brackets", bool(*shortcuts.pageBrackets));
  wire::put(json.get(), "candidate_edge_character",
            bool(*shortcuts.candidateEdgeCharacter));
  wire::put(json.get(), "page_comma_period", bool(*shortcuts.pageCommaPeriod));
  wire::put(json.get(), "page_shift_tab", bool(*shortcuts.pageShiftTab));
  wire::put(json.get(), "select_semicolon_quote",
            bool(*shortcuts.selectSemicolonQuote));
  wire::put(json.get(), "select_ctrl", bool(*shortcuts.selectCtrl));
  auto saveKeys = [&](const char *name, const auto &option) {
    wire::put(json.get(), name, Key::keyListToString(*option));
  };
  saveKeys("language_switch_keys", shortcuts.languageSwitchKeys);
#if WETYPE_ENABLE_AI
  saveKeys("ai_assistant_keys", shortcuts.aiAssistantKeys);
#endif
  saveKeys("v_mode_keys", shortcuts.vModeKeys);
  saveKeys("half_full_keys", shortcuts.halfFullKeys);
  saveKeys("punctuation_switch_keys", shortcuts.punctuationSwitchKeys);
  saveKeys("traditional_switch_keys", shortcuts.traditionalSwitchKeys);
  saveKeys("previous_page_keys", shortcuts.previousPageKeys);
  saveKeys("next_page_keys", shortcuts.nextPageKeys);
  saveKeys("second_candidate_keys", shortcuts.secondCandidateKeys);
  saveKeys("third_candidate_keys", shortcuts.thirdCandidateKeys);
  wire::put(json.get(), "auto_update", bool(*config.update->autoUpdate));

  return json;
}

// 原生配置页往往提交整棵配置树。以编辑前的值为准，只合并变化的字段。
inline wire::Json changedPreferences(const WeTypeConfig &before,
                                     const WeTypeConfig &after) {
  auto previous = serializePreferences(before);
  auto current = serializePreferences(after);
  auto changes = wire::object();
  json_object_object_foreach(current.get(), key, value) {
    if (!json_object_equal(wire::get(previous.get(), key), value))
      json_object_object_add(changes.get(), key, json_object_get(value));
  }
  return changes;
}
} // namespace wetype_config
