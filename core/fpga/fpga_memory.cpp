#include "fpga/fpga_memory.h"

bool beamedge::FPGA_Memory__DDR::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}

bool beamedge::FPGA_Memory__FIRBram::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}

bool beamedge::FPGA_Memory__SGBram::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}

bool beamedge::FPGA_Memory__CircularBufferBram::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}
