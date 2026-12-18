#ifndef BEAMEDGE_FPGA_SELF_TEST_H
#define BEAMEDGE_FPGA_SELF_TEST_H

#include <string>

namespace beamedge
{
    class FPGAController;

    /**
     * @brief Run the startup FPGA hardware self-test.
     *
     * @note Resets the FPGA datapath, checks FIR/circular-buffer capability
     * @note consistency, and writes/reads/zeroes a small window at offset 0
     * @note of fir_bram, sg_bram and cbuf_bram.
     *
     * @param controller configured FPGA controller (cannot be NULL).
     * @param error optional detailed error message on failure.
     *
     * @retval true: self-test passed.
     * @retval false: self-test failed.
     */
    bool RunFPGAHardwareSelfTest(FPGAController *controller, std::string *error);
}

#endif
