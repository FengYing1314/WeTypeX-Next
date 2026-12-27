#include "../src/plugin/preferences.hpp"
#include "../src/common/clipboard_history.hpp"
#include "../src/settings/original_windows.hpp"
#include "../src/settings/preferences.hpp"
#include <QTemporaryDir>
#include <QTimer>
#include <stdexcept>

namespace {
void check(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}
void write(const std::string &bytes) {
  std::ofstream out(wetype::preferences::path());
  out << bytes;
  check(bool(out), "临时配置写入失败");
}
} // namespace

int main(int argc, char **argv) {
  QTemporaryDir temp;
  check(temp.isValid(), "临时环境");
  qputenv("HOME", temp.path().toUtf8());
  qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
  QApplication app(argc, argv);
  using namespace wetype::preferences;
  std::filesystem::create_directories(path().parent_path());
  write(
      R"({"standalone":0,"smart_input":1,"old":18446744073709551613,"fuzzy_nl":1})");
  auto initial = read();
  check(bool(initial), "兼容旧开关");
  wetype_config::WeTypeConfig before;
  wetype_config::loadPreferences(before, initial.get());
  auto after = before;
  after.input.mutableValue()->smartInput.setValue(false);
  auto patch = wetype_config::changedPreferences(before, after);
  check(json_object_object_length(patch.get()) == 1 &&
            !wire::number(patch.get(), "smart_input", 1),
        "普通选项不能改动其他字段");
  check(!wetype_config::sameEngineSettings(before, after), "智能拼写影响引擎会话");
  auto display = before;
  display.appearance.mutableValue()->autoSpace.setValue(true);
  display.phrases.mutableValue()->clipboard.setValue(true);
  check(wetype_config::sameEngineSettings(before, display), "显示偏好不改变引擎");
  display.input.mutableValue()->wechatEmoji.setValue(!*before.input->wechatEmoji);
  check(!wetype_config::sameEngineSettings(before, display), "微信专用开关影响引擎");
  display = before;
  display.input.mutableValue()->cloudCandidates.setValue(false);
  auto offline = display;
  offline.input.mutableValue()->standalone.setValue(true);
  check(!wetype_config::sameEngineSettings(display, offline), "无云候选也要切换联网策略");
  auto snapshot = settings_ui::deviceData(
      wire::parse(R"({"group_id":9007199254740993,"func_switch":9007199254740997})"));
  check(snapshot.value("group_id").toString() == "9007199254740993" &&
            snapshot.value("func_switch").toInt() == 5, "Qt 不得舍入组号或丢失开关低位");
  auto device = before;
  device.devices.mutableValue()->dictionarySync.setValue(true);
  check(!json_object_object_length(
            wetype_config::changedPreferences(before, device).get()) &&
            (wetype_config::deviceMask(device) ^ wetype_config::deviceMask(before)) == 4,
        "设备修改必须单独得到远端成功响应后才能保存");
  auto engine = wire::object();
  wetype_config::engineOptions(engine.get(), before, false);
  check(wire::number(engine.get(), "fuzzy_nl") &&
            !wire::get(engine.get(), "standalone") &&
            !wire::number(engine.get(), "wechat_emoji"),
        "按客户端生成引擎请求");

  after.input.mutableValue()->cloudCandidates.setValue(true);
  after.input.mutableValue()->standalone.setValue(true);
  wetype_config::engineOptions(engine.get(), after, false);
  check(!wire::number(engine.get(), "cloud_candidates") &&
            *after.input->cloudCandidates,
        "单机时关闭会话云候选，不覆盖用户的长期偏好");

  original_ui::Toggle toggle(false);
  settings_ui::bindToggle(&toggle, "standalone");
  bool warning = false;
  const int held = open(path().parent_path().c_str(), O_DIRECTORY | O_RDONLY);
  check(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0,
        "模拟另一个编辑器写入");
  auto dismiss = [&] {
    if (auto *box =
            qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
      warning = true;
      box->accept();
    }
  };
  QTimer::singleShot(0, dismiss);
  toggle.click();
  close(held);
  check(warning && !toggle.isChecked(), "写锁冲突时恢复界面");
  if (geteuid() != 0) {
    warning = false;
    chmod(path().parent_path().c_str(), 0555);
    QTimer::singleShot(0, dismiss);
    toggle.click();
    chmod(path().parent_path().c_str(), 0700);
  }
  check(warning && !toggle.isChecked() &&
            !wire::number(read().get(), "standalone"),
        "写入失败必须提示并恢复界面和配置");
  toggle.click();
  check(toggle.isChecked() && wire::number(read().get(), "standalone"),
        "单机开关写入");
  check(update(patch.get()) == Result::Saved, "并发编辑后按字段合并");
  auto merged = read();
  check(!wire::number(merged.get(), "smart_input") &&
            wire::number(merged.get(), "standalone") &&
            wire::dump(merged.get()).find("18446744073709551613") !=
                std::string::npos,
        "保留大整数和其他入口的修改");
  auto large = wire::object();
  wire::put(large.get(), "large", std::string(maxBytes, 'x'));
  check(update(large.get()) == Result::TooLarge &&
            json_object_equal(merged.get(), read().get()),
        "超限不覆盖");
  write("{" + std::string(maxBytes - 2, ' ') + "}");
  check(bool(read()), "16 KiB 边界");
  write("{\"standalone\":null}");
  check(!read() && settings_ui::readSettings().value("standalone").toBool() &&
            update(patch.get()) == Result::Invalid,
        "损坏配置只离线使用");
  std::filesystem::remove(path());
  std::filesystem::create_symlink("user.json", path());
  check(!read() && update(patch.get()) == Result::Invalid, "拒绝覆盖断链");
  write("{}");
  check(update(patch.get()) == Result::Saved &&
            std::filesystem::is_symlink(path()),
        "编辑保留符号链接");
  struct stat st{};
  check(!stat(path().c_str(), &st) && (st.st_mode & 0777) == 0600,
        "用户文件权限");
  if (WETYPE_ENABLE_THEME) {
    const auto configDir = path().parent_path();
    const auto classic = configDir / "conf/classicui.conf";
    const auto backup = configDir / "wetype-appearance-backup.json";
    std::filesystem::create_directories(classic.parent_path());
    const std::string content = "Font=Sans Bold 12.5px\r\n[Other]\r\nKey=value\r\n";
    check(wetype::replacePrivateFile(classic, content), "预置共享主题");
    check(wetype::readClassicAppearance(10, 0).size == 13, "小数字号与设置页统一取整");
    check(settings_ui::writeSetting("theme_mode", 2), "设置页改主题");
    check(wire::str(wetype::readJsonFile(backup).get(), "content") == content,
          "备份保留完整原文");
    check(settings_ui::writeSettings({}, "测试字体"), "设置页单独改字体");
    auto size = wire::object();
    wire::put(size.get(), "candidate_size", 17);
    check(wetype::savePreferences(size.get()) == Result::Saved, "原生表单改字号");
    const auto applied = wetype::readClassicAppearance(10, 0);
    check(applied.font.description() == "测试字体 Bold 17px" && applied.mode == 2 &&
              wire::str(wetype::readJsonFile(backup).get(), "content") == content,
          "应用字号须保留字体、单位、主题和首次备份");
    if (geteuid() != 0) {
      // 偏好父目录只读，已存在的共享外观目录仍可写。
      chmod(configDir.c_str(), 0555);
      wire::put(size.get(), "candidate_size", 11);
      const auto result = wetype::savePreferences(size.get());
      chmod(configDir.c_str(), 0700);
      check(result == Result::WriteError &&
                wetype::readClassicAppearance(10, 0).size == 17 &&
                wire::number(read().get(), "candidate_size") == 17,
            "偏好保存失败时恢复原共享文件");
    }
  }
  namespace history = wetype::clipboard_history;
  const auto state = path().parent_path() / "test-state";
  const auto file = state / "clipboard-history.json";
  history::remember(state, "第5章");
  check(!history::visible(state) && std::filesystem::is_regular_file(file),
        "关闭展示后不显示历史，也不删除已有文件");
  write(R"({"clipboard_enabled":1})");
  check(history::visible(state)->at(0) == "第5章", "开启后恢复历史");
  check(!stat(file.c_str(), &st) && (st.st_mode & 0777) == 0600, "历史文件权限");
  history::remember(state, "第5章");
  struct stat again{};
  check(!stat(file.c_str(), &again) && st.st_ino == again.st_ino,
        "内容未变时不重复写文件");
  for (int index = 0; index < 21; ++index)
    history::remember(state, std::to_string(index));
  history::remember(state, "2");
  const auto entries = history::visible(state).value();
  check(entries.size() == 20 && entries.front() == "2" &&
            std::count(entries.begin(), entries.end(), "2") == 1, "去重并限制历史条数");
  const std::string escaped(history::maxBytes - 1, '\x01');
  for (int i = 0; i < int(history::maxEntries); ++i)
    history::remember(state, char('a' + i) + escaped);
  const auto full = history::visible(state).value();
  check(full.size() == history::maxEntries && full.back() == "a" + escaped,
        "最大长度的历史在 JSON 转义后仍可完整读回");
  write("{");
  check(!history::visible(state), "偏好损坏时隐藏旧记录");
  std::filesystem::remove(path());
  check(!mkfifo(path().c_str(), 0600) && !read() &&
            update(patch.get()) == Result::Invalid, "非普通文件不阻塞或覆盖");
}
