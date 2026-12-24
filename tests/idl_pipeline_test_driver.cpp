// IDL Pipeline 生成验证驱动 idl_pipeline_test_driver.cpp
/*
  职责：
  - 使用包含多种 IDL 能力的固定样例调用正式 prepare_idl 流水线；
  - 验证解析、zrddsgen、Adapter 生成和命令行编译可以连续完成；
  - 输出流水线 JSON，供人工或脚本核对产物位置；
  - 不启动 DDSService 监听端口。
*/
#include "../DDSService/idl_pipeline_core.h"

#include <iostream>
#include <string>

int main()
{
    const std::string idl = R"IDL(
enum SensorMode
{
    MODE_OFF = 0,
    MODE_ON = 1,
    MODE_ERROR = 5
};

typedef sequence<unsigned short, 4> CodeSequence;
typedef long LongTriple[3];

@Nested
struct Position
{
    double x;
    double y;
};

struct BaseRecord
{
    long inherited_id;
};

struct AdapterCapabilitySample : BaseRecord
{
    long id; //@key
    boolean active;
    octet quality;
    char grade;
    short signed16;
    unsigned short unsigned16;
    long signed32;
    unsigned long unsigned32;
    long long signed64;
    unsigned long long unsigned64;
    float ratio;
    double value;
    string<32> name;
    SensorMode mode;
    Position position;
    long readings[3];
    short matrix[2][2];
    LongTriple alias_readings;
    sequence<double, 4> history;
    CodeSequence codes;
    sequence<string<8>, 3> labels;
    string<8> aliases[2];
    sequence<long, 2> buckets[2];
    sequence<SensorMode, 3> modes;
    Position positions[2];
    sequence<Position, 2> path;
};
)IDL";

    const std::string result = IdlPipeline::prepare_idl(idl);
    std::cout << result;
    if (result.find("\"ok\":true") == std::string::npos)
        return 1;

    // 尚未实现完整语义的 IDL 特性必须明确拒绝，不能生成可能截断数据的 DLL。
    IdlAdapter::Schema schema;
    std::string error;
    std::string hint;
    if (IdlAdapter::parse_schema("struct Invalid { long bits; @bitwidth(3) };", schema, error, hint) ||
        error.find("@bitwidth") == std::string::npos)
        return 2;
    if (IdlAdapter::parse_schema("union Invalid switch(long) { case 1: long value; };", schema, error, hint) ||
        error.find("union") == std::string::npos)
        return 3;
    return 0;
}
