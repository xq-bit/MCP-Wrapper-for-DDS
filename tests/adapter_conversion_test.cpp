// Adapter 转换测试 adapter_conversion_test.cpp
/*
  职责：
  - 直接编译生成的 adapter_entry.cpp；
  - 覆盖标量、枚举、继承、嵌套结构、数组和 sequence 的 JSON 双向转换；
  - 验证范围、缺失字段和非法值会被拒绝；
  - 不创建 DDS 实体，也不连接 DDSService。
*/
#include "../work/AdapterCapabilitySample/adapter_entry.cpp"

#include <cstring>
#include <iostream>

int main()
{
    const char* json =
        "{"
        "\"inherited_id\":99,"
        "\"id\":7,"
        "\"active\":true,"
        "\"quality\":255,"
        "\"grade\":\"A\","
        "\"signed16\":-32768,"
        "\"unsigned16\":65535,"
        "\"signed32\":-2147483647,"
        "\"unsigned32\":4294967295,"
        "\"signed64\":-9223372036854775807,"
        "\"unsigned64\":18446744073709551615,"
        "\"ratio\":1.25,"
        "\"value\":23.5,"
        "\"name\":\"sensor-001\","
        "\"mode\":\"MODE_ON\","
        "\"position\":{\"x\":1.5,\"y\":2.5},"
        "\"readings\":[1,2,3],"
        "\"matrix\":[[1,2],[3,4]],"
        "\"alias_readings\":[4,5,6],"
        "\"history\":[1.25,2.5],"
        "\"codes\":[10,20],"
        "\"labels\":[\"left\",\"right\"],"
        "\"aliases\":[\"alpha\",\"beta\"],"
        "\"buckets\":[[10],[20,21]],"
        "\"modes\":[\"MODE_OFF\",5],"
        "\"positions\":[{\"x\":3,\"y\":4},{\"x\":5,\"y\":6}],"
        "\"path\":[{\"x\":7,\"y\":8},{\"x\":9,\"y\":10}]"
        "}";

    AdapterCapabilitySample sample;
    if (!AdapterCapabilitySampleInitialize(&sample))
    {
        std::cerr << "sample initialization failed\n";
        return 1;
    }
    if (!AdapterCapabilitySampleFromJsonText(json, &sample))
    {
        std::cerr << g_adapter_error << "\n";
        AdapterCapabilitySampleFinalize(&sample);
        return 2;
    }

    if (sample.inherited_id != 99 || !sample.active || sample.quality != 255 || sample.grade != 'A' ||
        sample.readings[2] != 3 || sample.matrix[1][0] != 3 || sample.alias_readings[0] != 4 ||
        sample.history.length() != 2 || sample.codes[1] != 20 ||
        sample.labels.length() != 2 || std::strcmp(sample.labels[1], "right") != 0 ||
        std::strcmp(sample.aliases[0], "alpha") != 0 || sample.buckets[1][1] != 21 ||
        sample.modes.length() != 2 || sample.modes[1] != MODE_ERROR ||
        sample.positions[1].y != 6.0 || sample.path.length() != 2 || sample.path[1].x != 9.0)
    {
        std::cerr << "converted sample values do not match\n";
        AdapterCapabilitySampleFinalize(&sample);
        return 3;
    }

    char output[8192] = {};
    const int code = AdapterCapabilitySampleToJsonText(&sample, output, sizeof(output));
    AdapterCapabilitySampleFinalize(&sample);
    if (code != DDS_RETCODE_OK)
    {
        std::cerr << g_adapter_error << "\n";
        return 4;
    }
    if (std::strstr(output, "\"inherited_id\":99") == NULL ||
        std::strstr(output, "\"mode\":\"MODE_ON\"") == NULL ||
        std::strstr(output, "\"labels\":[\"left\",\"right\"]") == NULL ||
        std::strstr(output, "\"path\":[{\"x\":7") == NULL)
    {
        std::cerr << "round-trip JSON does not contain expected values\n" << output << "\n";
        return 5;
    }

    // 标准 JSON Unicode 转义需要转换为 UTF-8，便于外部 JSON 库直接调用 Adapter。
    std::string unicode_json(json);
    unicode_json.replace(
        unicode_json.find("sensor-001"),
        std::strlen("sensor-001"),
        "\\u4f20\\u611f\\ud83d\\ude80");
    AdapterCapabilitySample unicode_sample;
    if (!AdapterCapabilitySampleInitialize(&unicode_sample))
    {
        std::cerr << "Unicode sample initialization failed\n";
        return 6;
    }
    const bool unicode_ok =
        AdapterCapabilitySampleFromJsonText(unicode_json.c_str(), &unicode_sample) &&
        std::strcmp(unicode_sample.name, "\xe4\xbc\xa0\xe6\x84\x9f\xf0\x9f\x9a\x80") == 0;
    AdapterCapabilitySampleFinalize(&unicode_sample);
    if (!unicode_ok)
    {
        std::cerr << "Unicode JSON escape conversion failed\n";
        return 6;
    }

    const auto expect_invalid = [](const std::string& invalid_json) -> bool
    {
        AdapterCapabilitySample invalid_sample;
        if (!AdapterCapabilitySampleInitialize(&invalid_sample))
            return false;
        const bool accepted = AdapterCapabilitySampleFromJsonText(invalid_json.c_str(), &invalid_sample);
        AdapterCapabilitySampleFinalize(&invalid_sample);
        return !accepted;
    };

    std::string invalid_range(json);
    invalid_range.replace(invalid_range.find("\"quality\":255"), std::strlen("\"quality\":255"), "\"quality\":256");
    std::string invalid_array(json);
    invalid_array.replace(invalid_array.find("\"readings\":[1,2,3]"), std::strlen("\"readings\":[1,2,3]"), "\"readings\":[1,2]");
    std::string unexpected_field(json);
    unexpected_field.insert(unexpected_field.size() - 1, ",\"unexpected\":1");
    if (!expect_invalid(invalid_range) || !expect_invalid(invalid_array) || !expect_invalid(unexpected_field))
    {
        std::cerr << "invalid JSON was unexpectedly accepted\n";
        return 7;
    }

    std::cout << output << "\n";
    return 0;
}
