#include <cstdint>
#include <string>
#include <vector>
#include "fpga/self_test/self_test.h"
#include "fpga/fpga_controller.h"
#include "fpga/fpga_api.h"
#include "fpga/fpga_data_conversion.h"
#include "misc/aligned_buffer.h"
#include "logger/check.h"

namespace
{
    constexpr uint32_t SELF_TEST_BYTES = 1024U;
    constexpr uint32_t SELF_TEST_WORDS = SELF_TEST_BYTES / sizeof(uint32_t);

    void SetError(std::string *error, const std::string &message)
    {
        if (error != nullptr)
            *error = message;
    }

    bool TestMemoryAtZero(beamedge::FPGAMemoryTemplate *memory,
                          const char *name,
                          std::string *error)
    {
        if (memory == nullptr)
        {
            SetError(error, std::string(name) + ": memory is null");
            return false;
        }
        if (static_cast<uint64_t>(memory->MaxSizeBytes()) < SELF_TEST_BYTES)
        {
            SetError(error, std::string(name) + ": capacity smaller than self-test window");
            return false;
        }

        std::vector<uint32_t> pattern(SELF_TEST_WORDS);
        for (uint32_t i = 0; i < SELF_TEST_WORDS; ++i)
            pattern[i] = 0xA5A55A5AU ^ (0x9E3779B9U * i);

        std::string failure;
        bool wrote = false;
        try
        {
            beamedge::AlignedBufferDMA buffer;
            buffer.from_vector(pattern);
            wrote = memory->WriteMemory(&buffer, 0, SELF_TEST_BYTES);
            if (!wrote)
            {
                failure = "write failed";
            }
            else
            {
                beamedge::AlignedBufferDMA readback;
                if (!memory->ReadMemory(&readback, 0, SELF_TEST_BYTES))
                {
                    failure = "read failed";
                }
                else if (readback.size() < SELF_TEST_BYTES)
                {
                    failure = "short read";
                }
                else
                {
                    const uint32_t *data = readback.as<const uint32_t>();
                    for (uint32_t i = 0; i < SELF_TEST_WORDS; ++i)
                    {
                        if (data[i] != pattern[i])
                        {
                            failure = "compare mismatch at word " + std::to_string(i) +
                                      " (expected " + std::to_string(pattern[i]) +
                                      ", got " + std::to_string(data[i]) + ")";
                            break;
                        }
                    }
                }
            }
        }
        catch (const std::exception &e)
        {
            failure = e.what();
        }

        /* Always clear the tested window, including a partially completed test. */
        try
        {
            std::vector<uint32_t> zeros(SELF_TEST_WORDS, 0);
            beamedge::AlignedBufferDMA zero_buffer;
            zero_buffer.from_vector(zeros);
            if (!memory->WriteMemory(&zero_buffer, 0, SELF_TEST_BYTES))
            {
                if (failure.empty())
                    failure = "zero fill failed";
                else
                    failure += "; zero fill failed";
            }
        }
        catch (const std::exception &e)
        {
            const std::string zero_error = std::string("zero fill failed: ") + e.what();
            if (failure.empty())
                failure = zero_error;
            else
                failure += "; " + zero_error;
        }

        if (!failure.empty())
        {
            SetError(error, std::string(name) + ": " + failure);
            return false;
        }
        return true;
    }
}

bool beamedge::RunFPGAHardwareSelfTest(FPGAController *controller, std::string *error)
{
    if (controller == nullptr)
    {
        SetError(error, "fpga controller is null");
        return false;
    }

    try
    {
        if (!beamedge::FPGA_API__ADC__ResetADC(controller))
        {
            SetError(error, "ADC reset failed");
            return false;
        }
        if (!beamedge::FPGA_API__CBUF__ResetCircularBuffer(controller))
        {
            SetError(error, "circular buffer reset failed");
            return false;
        }
        if (!beamedge::FPGA_API__PDLY__ResetPredelay(controller))
        {
            SetError(error, "predelay reset failed");
            return false;
        }
        if (!beamedge::FPGA_API__FIR__ResetFIR(controller))
        {
            SetError(error, "FIR reset failed");
            return false;
        }
        if (!beamedge::FPGA_API__DMA__ResetDMA(controller))
        {
            SetError(error, "DMA reset failed");
            return false;
        }

        uint32_t fir_max_length = 0;
        if (!controller->dev__fir_filter_bank.ReadSingleRegister(
                beamedge::FIR_Filter_Bank__Registers::FIR_MAX_LEN,
                &fir_max_length))
        {
            SetError(error, "cannot read FIR_MAX_LEN");
            return false;
        }
        if (fir_max_length == 0 || (fir_max_length & (fir_max_length - 1)) != 0)
        {
            SetError(error, "invalid FIR_MAX_LEN: " + std::to_string(fir_max_length));
            return false;
        }
        const uint64_t fir_coefficient_bytes =
            static_cast<uint64_t>(fir_max_length) * ADC_CHANNEL_NUMBER * sizeof(uint32_t);
        if (fir_coefficient_bytes > controller->mem__fir_bram.MaxSizeBytes())
        {
            SetError(error, "FIR_MAX_LEN exceeds fir_bram capacity");
            return false;
        }

        const uint32_t signal_points = controller->dev__circular_buffer.SignalPoints();
        const uint64_t circular_buffer_bytes =
            static_cast<uint64_t>(signal_points) * ADC_FRAME_WORD_SIZE * sizeof(uint32_t);
        if (circular_buffer_bytes > controller->mem___circular_buffer_bram.MaxSizeBytes())
        {
            SetError(error, "circular buffer points exceed cbuf_bram capacity");
            return false;
        }

        if (!TestMemoryAtZero(&controller->mem__fir_bram, "fir_bram", error))
            return false;
        if (!TestMemoryAtZero(&controller->mem__sg_bram, "sg_bram", error))
            return false;
        if (!TestMemoryAtZero(&controller->mem___circular_buffer_bram, "cbuf_bram", error))
            return false;
        return true;
    }
    catch (const std::exception &e)
    {
        SetError(error, e.what());
        return false;
    }
}
