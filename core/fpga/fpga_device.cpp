#include <cmath>
#include <limits>
#include "fpga/fpga_device.h"
#include "logger/check.h"

/* ---------------------------------------------------------------------- */
/* -------------------------------- AXI DMA ----------------------------- */
/* ---------------------------------------------------------------------- */

beamedge::FPGA_Device__AXIDirectMemoryAccess::FPGA_Device__AXIDirectMemoryAccess()
{
    this->s2mm_transfer_register_length = 0;
    this->GenerateRegisterTable();
    this->SetRegisterOffsetDefault();
}

void beamedge::FPGA_Device__AXIDirectMemoryAccess::GenerateRegisterTable()
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    this->register_table = {
        {&this->offset_SG_CTL, "SG_CTL", beamedge::AXI_DMA__Registers::SG_CTL},
        {&this->offset_S2MM_DMACR, "S2MM_DMACR", beamedge::AXI_DMA__Registers::S2MM_DMACR},
        {&this->offset_S2MM_DMASR, "S2MM_DMASR", beamedge::AXI_DMA__Registers::S2MM_DMASR},
        {&this->offset_S2MM_CURDESC, "S2MM_CURDESC", beamedge::AXI_DMA__Registers::S2MM_CURDESC},
        {&this->offset_S2MM_CURDESC_MSB, "S2MM_CURDESC_MSB", beamedge::AXI_DMA__Registers::S2MM_CURDESC_MSB},
        {&this->offset_S2MM_TAILDESC, "S2MM_TAILDESC", beamedge::AXI_DMA__Registers::S2MM_TAILDESC},
        {&this->offset_S2MM_TAILDESC_MSB, "S2MM_TAILDESC_MSB", beamedge::AXI_DMA__Registers::S2MM_TAILDESC_MSB},
        {&this->offset_S2MM_DA, "S2MM_DA", beamedge::AXI_DMA__Registers::S2MM_DA},
        {&this->offset_S2MM_DA_MSB, "S2MM_DA_MSB", beamedge::AXI_DMA__Registers::S2MM_DA_MSB},
        {&this->offset_S2MM_LENGTH, "S2MM_LENGTH", beamedge::AXI_DMA__Registers::S2MM_LENGTH}};
}

bool beamedge::FPGA_Device__AXIDirectMemoryAccess::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    {
        std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
        beamedge::__JsonStringParseINT<uint32_t>(&this->s2mm_transfer_register_length, obj, "s2mm-length-register-width", true);
    }
    this->config_done = true;
    return true;
}

void beamedge::AXI_DMA_ScatterGatherDescriptor_ToDefault(beamedge::ScatterGatherDescriptor *descriptor)
{
    memset(descriptor, 0, sizeof(beamedge::ScatterGatherDescriptor));
}

void beamedge::CreateDMAScatterGatherDescriptorChain(std::vector<beamedge::ScatterGatherDescriptor> *descriptor_list,
                                                  const beamedge::SGDescriptorConfig &config)
{
    PARAM_CHECK(!(config.buffer_size == 0 || config.buffer_count == 0), "fpga", " Buffer size or buffer count should not be 0.");
    PARAM_CHECK(config.buffer_size % beamedge::DMA_BUFFER_ALIGNMENT_1_WORD == 0, "fpga", " Buffer size must aligned to 1 word");
    PARAM_CHECK(config.buffer_size <= beamedge::DMA_MAX_BUFFER_LENGTH, "fpga", " Buffer size must be smaller than " + std::to_string(beamedge::DMA_MAX_BUFFER_LENGTH) + " bytes.");

    descriptor_list->resize(config.buffer_count);
    /* Operate as normal link list */
    for (uint32_t i = 0; i < config.buffer_count; i++)
    {
        beamedge::AXI_DMA_ScatterGatherDescriptor_ToDefault(&(*descriptor_list)[i]);
        /* Next descriptor address (in bytes) = (i + 1) * 64U. */
        (*descriptor_list)[i].NXTDESC = (i + 1) * sizeof(beamedge::ScatterGatherDescriptor) + config.sg_bram_fpga_base_addr;
        /* Current descriptor address */
        (*descriptor_list)[i].ALIGNMENT_0_CURRENT_ADDR = i * sizeof(beamedge::ScatterGatherDescriptor) + config.sg_bram_fpga_base_addr;
        /* Previous descriptor address */
        if (i == 0)
        {
            (*descriptor_list)[i].ALIGNMENT_1_PREVIOUS_ADDR = INVALID_SG_DESCRIPTOR_POINTER;
        }
        else
        {
            (*descriptor_list)[i].ALIGNMENT_1_PREVIOUS_ADDR = (i - 1) * sizeof(beamedge::ScatterGatherDescriptor) + config.sg_bram_fpga_base_addr;
        }
        /* Current buffer address (in bytes) = i * buffer size */
        (*descriptor_list)[i].BUFFER_ADDRESS = i * config.buffer_size + config.ddr_fpga_base_addr;
        (*descriptor_list)[i].ALIGNMENT_2_BUFFER_SIZE = config.buffer_size;
        /* Current buffer length CONTROL[25:0] = buffer size */
        (*descriptor_list)[i].CONTROL |= (config.buffer_size & beamedge::DMA_BUFFER_LENGTH_MASK);
    }
    /* Special operation for Cyclic DMA Mode */
    if (config.is_cyclic_dma_mode)
    {
        (*descriptor_list)[0].ALIGNMENT_1_PREVIOUS_ADDR = (*descriptor_list)[config.buffer_count - 1].ALIGNMENT_0_CURRENT_ADDR;
        (*descriptor_list)[config.buffer_count - 1].NXTDESC = (*descriptor_list)[0].ALIGNMENT_0_CURRENT_ADDR; /* point to begining */
    }
}

/* ---------------------------------------------------------------------- */
/* ---------------------------- ADC Controller -------------------------- */
/* ---------------------------------------------------------------------- */

beamedge::FPGA_Device__ADCController::FPGA_Device__ADCController()
{
    {
        std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
        this->max_fs = 10000.0;
        this->voltage_range_radius = 10.0;
        this->work_clock_frequency = 50000000.0;
    }

    this->GenerateRegisterTable();
    this->SetRegisterOffsetDefault();
}

void beamedge::FPGA_Device__ADCController::GenerateRegisterTable()
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    this->register_table = {
        {&this->offset_ADC_SCI, "ADC_SCI", beamedge::ADC_Controller__Registers::ADC_SCI},
        {&this->offset_ADC_SP, "ADC_SP", beamedge::ADC_Controller__Registers::ADC_SP},
        {&this->offset_ADC_SF, "ADC_SF", beamedge::ADC_Controller__Registers::ADC_SF},
        {&this->offset_ADC_STR, "ADC_STR", beamedge::ADC_Controller__Registers::ADC_STR},
        {&this->offset_ADC_NGF, "ADC_NGF", beamedge::ADC_Controller__Registers::ADC_NGF},
        {&this->offset_ADC_ERR, "ADC_ERR", beamedge::ADC_Controller__Registers::ADC_ERR},
        {&this->offset_ADC_RST, "ADC_RST", beamedge::ADC_Controller__Registers::ADC_RST},
        {&this->offset_ADC_CS, "ADC_CS", beamedge::ADC_Controller__Registers::ADC_CS}};
}

bool beamedge::FPGA_Device__ADCController::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    {
        std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
        beamedge::__JsonStringParseFLOAT<double>(&this->max_fs, obj, "max-sampling-frequency-hz", true);
        beamedge::__JsonStringParseFLOAT<double>(&this->voltage_range_radius, obj, "voltage-range-radius-v", true);
        beamedge::__JsonStringParseFLOAT<double>(&this->work_clock_frequency, obj, "work-clock-frequency-hz", true);
    }
    this->config_done = true;
    return true;
}

uint32_t beamedge::FPGA_Device__ADCController::GetSCIValueForSamplingFrequency(double fs) const
{
    PARAM_CHECK(this->config_done, "fpga", " Config not complete.");
    if (!std::isfinite(fs) || fs > this->max_fs || fs <= 1e-2)
        return 0xFFFFFFFF;
    uint32_t SCI;
    {
        std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
        const double sci_value = this->work_clock_frequency / (2.0 * fs);
        if (!std::isfinite(sci_value) || sci_value < 1.0 ||
            sci_value >= static_cast<double>(std::numeric_limits<uint32_t>::max()))
            return 0xFFFFFFFF;
        SCI = static_cast<uint32_t>(std::round(sci_value));
        if (SCI == 0 || SCI >= std::numeric_limits<uint32_t>::max())
            return 0xFFFFFFFF;
    }
    uint32_t SCI_u = SCI + 1;
    uint32_t SCI_l = SCI - 1;
    double f_SCI = this->SCI2FS(SCI);
    double f_SCI_u = this->SCI2FS(SCI_u);
    double f_SCI_l = this->SCI2FS(SCI_l);
    uint32_t result;
    if (std::abs(f_SCI - fs) <= std::abs(f_SCI_u - fs) && std::abs(f_SCI - fs) <= std::abs(f_SCI_l - fs))
        result = SCI;
    else if (std::abs(f_SCI_u - fs) <= std::abs(f_SCI - fs) && std::abs(f_SCI_u - fs) <= std::abs(f_SCI_l - fs))
        result = SCI_u;
    else if (std::abs(f_SCI_l - fs) <= std::abs(f_SCI - fs) && std::abs(f_SCI_l - fs) <= std::abs(f_SCI_u - fs))
        result = SCI_l;
    else
        result = SCI;
    /* Keep the same minimum as the vadc RTL: SCI_min = ceil(f_clk / (2 * f_max)).
       Writing a smaller SCI is silently ignored by the hardware. */
    const uint32_t sci_min = static_cast<uint32_t>(
        std::ceil(this->work_clock_frequency / (2.0 * this->max_fs)));
    return std::max(result, sci_min);
}

double beamedge::FPGA_Device__ADCController::SCI2FS(uint32_t SCI) const
{
    if (SCI == 0)
        return 0.0;
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    return this->work_clock_frequency / (2.0 * static_cast<double>(SCI));
}

double beamedge::FPGA_Device__ADCController::MaxSamplingFrequency() const
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    return this->max_fs;
}

double beamedge::FPGA_Device__ADCController::VoltageRangeRadius() const
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    return this->voltage_range_radius;
}

double beamedge::FPGA_Device__ADCController::WorkFrequency() const
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    return this->work_clock_frequency;
}

/* ---------------------------------------------------------------------- */
/* --------------------------- Circular Buffer -------------------------- */
/* ---------------------------------------------------------------------- */

beamedge::FPGA_Device__CircularBuffer::FPGA_Device__CircularBuffer()
{
    this->GenerateRegisterTable();
    this->SetRegisterOffsetDefault();
}

void beamedge::FPGA_Device__CircularBuffer::GenerateRegisterTable()
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    this->register_table = {
        {&this->offset_CBUF_FREEZE, "CBUF_FREEZE", beamedge::Circular_Buffer__Registers::CBUF_FREEZE},
        {&this->offset_CBUF_RST, "CBUF_RST", beamedge::Circular_Buffer__Registers::CBUF_RST},
        {&this->offset_CBUF_RS, "CBUF_RS", beamedge::Circular_Buffer__Registers::CBUF_RS},
        {&this->offset_CBUF_CBP, "CBUF_CBP", beamedge::Circular_Buffer__Registers::CBUF_CBP}};
}

bool beamedge::FPGA_Device__CircularBuffer::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    {
        std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
        beamedge::__JsonStringParseINT<uint32_t>(&this->signal_points, obj, "signal-points", true);
    }
    this->config_done = true;
    return true;
}

uint32_t beamedge::FPGA_Device__CircularBuffer::SignalPoints() const
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    return this->signal_points;
}

bool beamedge::FPGA_Device__CircularBuffer::Refreshed()
{
    uint32_t r_val;
    bool operation_status;
    operation_status = this->ReadSingleRegisterBIT(beamedge::Circular_Buffer__Registers::CBUF_RS, 1, &r_val);
    RUNTIME_CHECK(operation_status, "fpga", " Cannot read circular buffer.");
    return r_val == 1;
}

/* ---------------------------------------------------------------------- */
/* --------------------------- FIR Filter Bank -------------------------- */
/* ---------------------------------------------------------------------- */

beamedge::FPGA_Device__FIRFilterBank::FPGA_Device__FIRFilterBank()
{
    this->GenerateRegisterTable();
    this->SetRegisterOffsetDefault();
}

void beamedge::FPGA_Device__FIRFilterBank::GenerateRegisterTable()
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    this->register_table = {
        {&this->offset_FIR_RST, "FIR_RST", beamedge::FIR_Filter_Bank__Registers::FIR_RST},
        {&this->offset_FIR_U_FIR_LEN, "FIR_U_FIR_LEN", beamedge::FIR_Filter_Bank__Registers::FIR_U_FIR_LEN},
        {&this->offset_FIR_U_FIR_COEF, "FIR_U_FIR_COEF", beamedge::FIR_Filter_Bank__Registers::FIR_U_FIR_COEF},
        {&this->offset_FIR_LEN, "FIR_LEN", beamedge::FIR_Filter_Bank__Registers::FIR_LEN},
        {&this->offset_FIR_COEF_SCALE, "FIR_COEF_SCALE", beamedge::FIR_Filter_Bank__Registers::FIR_COEF_SCALE},
        {&this->offset_FIR_RSC, "FIR_RSC", beamedge::FIR_Filter_Bank__Registers::FIR_RSC},
        {&this->offset_FIR_RS, "FIR_RS", beamedge::FIR_Filter_Bank__Registers::FIR_RS},
        {&this->offset_FIR_MAX_LEN, "FIR_MAX_LEN", beamedge::FIR_Filter_Bank__Registers::FIR_MAX_LEN}};
}

bool beamedge::FPGA_Device__FIRFilterBank::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}

/* ---------------------------------------------------------------------- */
/* --------------------------- Pre-delay Unit --------------------------- */
/* ---------------------------------------------------------------------- */

beamedge::FPGA_Device__PreDelayUnit::FPGA_Device__PreDelayUnit()
{
    this->GenerateRegisterTable();
    this->SetRegisterOffsetDefault();
}

void beamedge::FPGA_Device__PreDelayUnit::GenerateRegisterTable()
{
    std::unique_lock<std::mutex> lock(this->mut); /* LOCK */
    this->register_table = {
        {&this->offset_PREDLY_CH1_CH2, "PREDLY_CH1_CH2", beamedge::PreDelay_Unit__Registers::PREDLY_CH1_CH2},
        {&this->offset_PREDLY_CH3_CH4, "PREDLY_CH3_CH4", beamedge::PreDelay_Unit__Registers::PREDLY_CH3_CH4},
        {&this->offset_PREDLY_CH5_CH6, "PREDLY_CH5_CH6", beamedge::PreDelay_Unit__Registers::PREDLY_CH5_CH6},
        {&this->offset_PREDLY_CH7_CH8, "PREDLY_CH7_CH8", beamedge::PreDelay_Unit__Registers::PREDLY_CH7_CH8},
        {&this->offset_PREDLY_CH9_CH10, "PREDLY_CH9_CH10", beamedge::PreDelay_Unit__Registers::PREDLY_CH9_CH10},
        {&this->offset_PREDLY_CH11_CH12, "PREDLY_CH11_CH12", beamedge::PreDelay_Unit__Registers::PREDLY_CH11_CH12},
        {&this->offset_PREDLY_CH13_CH14, "PREDLY_CH13_CH14", beamedge::PreDelay_Unit__Registers::PREDLY_CH13_CH14},
        {&this->offset_PREDLY_CH15_CH16, "PREDLY_CH15_CH16", beamedge::PreDelay_Unit__Registers::PREDLY_CH15_CH16},
        {&this->offset_PREDLY_FREEZE, "PREDLY_FREEZE", beamedge::PreDelay_Unit__Registers::PREDLY_FREEZE},
        {&this->offset_PREDLY_RST, "PREDLY_RST", beamedge::PreDelay_Unit__Registers::PREDLY_RST},
        {&this->offset_PREDLY_RS, "PREDLY_RS", beamedge::PreDelay_Unit__Registers::PREDLY_RS},
        {&this->offset_PREDLY_MAX_DLY, "PREDLY_MAX_DLY", beamedge::PreDelay_Unit__Registers::PREDLY_MAX_DLY}};
}

bool beamedge::FPGA_Device__PreDelayUnit::LoadFromJsonObj(const nlohmann::json &obj)
{
    this->LoadMainInfoFromJsonObj(obj);
    this->config_done = true;
    return true;
}
