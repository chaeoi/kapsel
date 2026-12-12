#include "boot_config.h"

#include <windows.h>
#include <yaml.h>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <unordered_set>

namespace {
std::wstring decode_utf8(std::string_view value)
{
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (!size) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::string_view scalar(const yaml_node_t& node)
{
    return {reinterpret_cast<const char*>(node.data.scalar.value), node.data.scalar.length};
}

std::wstring media_path(const std::wstring& directory, std::string_view value)
{
    const std::filesystem::path path(decode_utf8(value));
    if (path.empty() || (!path.is_absolute() && (path.has_root_name() || path.has_root_directory())))
        return {};
    auto result = (std::filesystem::path(directory) / path).lexically_normal();
    return result.make_preferred().native();
}

std::wstring parse_fields(yaml_document_t& document, const std::wstring& directory, BootConfig& config)
{
    const auto* root = yaml_document_get_root_node(&document);
    if (!root || root->type != YAML_MAPPING_NODE) return L"kapsel.yml 需要一组启动配置字段。";
    std::unordered_set<std::string_view> fields;
    for (auto pair = root->data.mapping.pairs.start; pair != root->data.mapping.pairs.top; ++pair) {
        const auto& key = *yaml_document_get_node(&document, pair->key);
        const auto& value = *yaml_document_get_node(&document, pair->value);
        if (key.type != YAML_SCALAR_NODE || value.type != YAML_SCALAR_NODE)
            return L"kapsel.yml 的字段必须是单个值。";
        const auto field = scalar(key);
        const auto text = scalar(value);
        const auto line = L"kapsel.yml 第 " + std::to_wstring(key.start_mark.line + 1) + L" 行";
        if (!fields.insert(field).second || text.find('\0') != std::string_view::npos)
            return line + L"字段重复或含无效字符。";
        if (field == "name" && !text.empty() && text.size() <= 160 &&
            text.find_first_of("\r\n") == std::string_view::npos) {
            config.name = decode_utf8(text);
        } else if (field == "display" && (text == "terminal" || text == "screen")) {
            config.terminal = text == "terminal";
        } else if (field == "disk_gib") {
            const auto end = text.data() + text.size();
            auto parsed = std::from_chars(text.data(), end, config.disk_gib);
            if (parsed.ec != std::errc{} || parsed.ptr != end ||
                config.disk_gib < 1 || config.disk_gib > 2048)
                return L"kapsel.yml 的 disk_gib 须为 1 到 2048 的整数。";
        } else if (field == "disk" || field == "seed" || field == "iso") {
            auto& path = field == "disk" ? config.disk : field == "seed" ? config.seed : config.iso;
            path = media_path(directory, text);
            if (path.empty() && !text.empty())
                return line + L"须填写相对路径或完整的 Windows 路径。";
        } else {
            return line + L"字段或值无效。";
        }
    }
    if (config.disk.empty() && config.iso.empty()) return L"请在 kapsel.yml 中填写 disk 或 iso。";
    if (!config.disk.empty() && _wcsicmp(config.disk.c_str(), config.seed.c_str()) == 0)
        return L"kapsel.yml 的 disk 和 seed 须指向不同文件。";
    if (!config.disk.empty() && _wcsicmp(config.disk.c_str(), config.iso.c_str()) == 0)
        return L"kapsel.yml 的 disk 和 iso 须指向不同文件。";
    return {};
}

std::string quote_yaml(const std::wstring& value)
{
    std::string quoted = "\"";
    for (const char character : utf8(value)) {
        if (character == '\\' || character == '"') quoted += '\\';
        quoted += character;
    }
    return quoted + '"';
}
}

std::string utf8(const std::wstring& value)
{
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring utf16(const std::string& value)
{
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (!size) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(),
                        static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::wstring portable_display_path(const std::wstring& directory, const std::wstring& file)
{
    if (file.empty()) return {};
    const std::filesystem::path path(file);
    const auto relative = path.lexically_relative(directory);
    if (relative.empty() || *relative.begin() == L"..") return file;
    return relative.generic_wstring();
}

std::wstring next_install_disk_path(const std::wstring& data_folder)
{
    const auto candidate = data_folder + L"\\system.qcow2";
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES)
        return candidate;
    for (unsigned index = 2; index < 1000; ++index) {
        const auto numbered = data_folder + L"\\system-" + std::to_wstring(index) + L".qcow2";
        if (GetFileAttributesW(numbered.c_str()) == INVALID_FILE_ATTRIBUTES)
            return numbered;
    }
    return data_folder + L"\\system-new.qcow2";
}

bool read_boot_config(const std::wstring& directory, BootConfig& config, std::wstring& error)
{
    std::ifstream file(std::filesystem::path(directory) / L"kapsel.yml", std::ios::binary);
    if (!file) {
        error = L"无法读取 kapsel.yml。请检查它是否与 Kapsel.exe 放在同一目录。";
        return false;
    }
    std::array<unsigned char, 16 * 1024 + 1> input{};
    file.read(reinterpret_cast<char*>(input.data()), input.size());
    if (file.bad() || static_cast<size_t>(file.gcount()) == input.size()) {
        error = L"无法读取 kapsel.yml，或文件超过 16 KiB。";
        return false;
    }
    yaml_parser_t parser{};
    if (!yaml_parser_initialize(&parser)) {
        error = L"无法初始化 YAML 解析器。";
        return false;
    }
    config.source.assign(reinterpret_cast<const char*>(input.data()), file.gcount());
    yaml_parser_set_input_string(&parser, input.data(), file.gcount());
    yaml_document_t document{};
    if (!yaml_parser_load(&parser, &document)) {
        error = L"kapsel.yml 第 " + std::to_wstring(parser.problem_mark.line + 1) + L" 行 YAML 语法错误。";
    } else {
        error = parse_fields(document, directory, config);
        yaml_document_delete(&document);
        if (error.empty() && !parser.stream_end_produced) {
            if (!yaml_parser_load(&parser, &document)) {
                error = L"kapsel.yml 的末尾含无效的 YAML。";
            } else {
                if (yaml_document_get_root_node(&document)) error = L"kapsel.yml 只接受一份配置。";
                yaml_document_delete(&document);
            }
        }
    }
    yaml_parser_delete(&parser);
    return error.empty();
}

bool save_installed_disk(const std::wstring& directory, const BootConfig& config,
                         const std::wstring& temporary_name)
{
    const auto destination = std::filesystem::path(directory) / L"kapsel.yml";
    const auto temporary = destination.parent_path() / temporary_name;
    const auto content = "name: " + quote_yaml(config.name) +
        "\ndisk: " + quote_yaml(portable_display_path(directory, config.disk)) +
        "\niso: " + quote_yaml(portable_display_path(directory, config.iso)) +
        "\ndisplay: screen\ndisk_gib: " + std::to_string(config.disk_gib) + "\n";

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.write(content.data(), content.size());
    output.close();
    bool saved = false;
    if (output) {
        std::ifstream input(destination, std::ios::binary);
        std::string previous(config.source.size(), '\0');
        input.read(previous.data(), previous.size());
        if (input && previous == config.source && input.peek() == std::char_traits<char>::eof()) {
            input.close();
            saved = MoveFileExW(temporary.c_str(), destination.c_str(),
                                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    }
    if (!saved) DeleteFileW(temporary.c_str());
    return saved;
}
