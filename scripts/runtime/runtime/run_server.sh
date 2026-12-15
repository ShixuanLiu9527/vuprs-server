#!/bin/bash
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BEAMEDGE_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
cd "${BEAMEDGE_ROOT}" || exit 1
# ------------------------------------ Config files -------------------------
FPGA_CONFIG="./configs/hardware/fpga_config.json"
SERVER_CONFIG="./configs/server_config.json"
ARRAY_CONFIG="./configs/array_config.json"
FIR_CONFIG="./configs/fir_config.json"
INFERENCE_CONFIG="./configs/rknn_config.json"
HYBRID_DEFAULT_CONFIG="./configs/hybrid_default_config.json"
LOGGER_CONFIG="./configs/logger_config.json"
# --------------------------- Security Check --------------------------------
RED='\033[1;31m'
GREEN='\033[1;32m'
BLUE='\033[1;34m'
NC='\033[0m'  # No Color
XDMA_DRIVER_NAME="./xdma.ko"
SERVER_NAME="./server"
FFTW_LIB_DIR="./fftw3"
RKNPU2_LIB_DIR="./rknpu2"
# Make sure only root user can use this script.
if [[ $EUID -ne 0 ]]; then
    echo -e "${RED}This script must be run as root.${NC}"
    exit 1
fi
# Check if ./xdma.ko, ./beamedge_server and ./fftw3 exist.
if [ ! -f "${XDMA_DRIVER_NAME}" ]; then
    echo -e "${RED}xdma driver: ${XDMA_DRIVER_NAME} not found.${NC}"
    exit 1
fi
if [ ! -f "${SERVER_NAME}" ]; then
    echo -e "${RED}server: ${SERVER_NAME} not found.${NC}"
    exit 1
fi
if [ ! -d "${FFTW_LIB_DIR}" ]; then
    echo -e "${RED}support shared dir: ${FFTW_LIB_DIR} not found.${NC}"
    exit 1
fi
for config_file in "${SERVER_CONFIG}" "${FPGA_CONFIG}" "${ARRAY_CONFIG}" "${FIR_CONFIG}" "${INFERENCE_CONFIG}" "${HYBRID_DEFAULT_CONFIG}" "${LOGGER_CONFIG}"; do
    if [ ! -f "${config_file}" ]; then
        echo -e "${RED}Config file not found: ${config_file}${NC}"
        exit 1
    fi
done
# -------------------------- Load xdma driver -------------------------------
# Remove the existing xdma kernel module
lsmod | grep xdma  # List module and find xdma
if [ $? -eq 0 ]; then
    rmmod xdma
fi
echo -e "Loading xdma driver... "
# Load the driver and enable interrupt mode (interrupt mode = MSI-X).
# Note: The interrupt mode can be configured by passing an argument to the insmod command.
# interrupt_mode=0: auto
# interrupt_mode=1: MSI
# interrupt_mode=2: legacy
# interrupt_mode=3: MSI-X
# interrupt_mode=4: do not use interrupt, poll mode only
insmod ./xdma.ko interrupt_mode=3
# Check if the driver was loaded successfully.
if [ $? -ne 0 ]; then
    echo -e "${RED}Error: Kernel module did not load properly.${NC}"
    echo -e "${RED}FAILED${NC}"
    exit 1
fi
# Check if xdma has been successfully loaded.
cat /proc/devices | grep xdma > /dev/null
returnVal=$?
if [ $returnVal == 0 ]; then
    echo -e "The Kernel module installed correctly and the xmda devices were recognized."
else
    echo -e "${RED}Error: The Kernel module installed correctly, but no devices were recognized.${NC}"
    echo -e "${RED}FAILED${NC}"
    exit 1
fi
echo -e "${GREEN}DONE${NC}"
sleep 1
# Change environment path
export LD_LIBRARY_PATH="${FFTW_LIB_DIR}":$LD_LIBRARY_PATH
export LD_LIBRARY_PATH="${RKNPU2_LIB_DIR}":$LD_LIBRARY_PATH
# Start server
echo -e "--- Start Server ---"
echo -e ""
echo -e "server: ${BLUE}${SERVER_NAME}${NC}"
echo -e "config files:"
echo -e "  Server: ${BLUE}${SERVER_CONFIG}${NC}"
echo -e "  FPGA: ${BLUE}${FPGA_CONFIG}${NC}"
echo -e "  Beam Forming array: ${BLUE}${ARRAY_CONFIG}${NC}"
echo -e "  FIR Filter Bank: ${BLUE}${FIR_CONFIG}${NC}"
echo -e ""
sleep 1
PID_FILE="/run/beamedge.pid"
if [ -d /run ] && [ -w /run ]; then
    echo $$ > "${PID_FILE}"
fi
exec "${SERVER_NAME}" \
    --server-config "${SERVER_CONFIG}" \
    --fpga-config "${FPGA_CONFIG}" \
    --array-config "${ARRAY_CONFIG}" \
    --fir-config "${FIR_CONFIG}" \
    --inference-config "${INFERENCE_CONFIG}" \
    --hybrid-bf-default-config "${HYBRID_DEFAULT_CONFIG}" \
    --logger-config "${LOGGER_CONFIG}"
