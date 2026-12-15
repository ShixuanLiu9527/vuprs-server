#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/select.h>
#include <sys/mman.h>
#endif
#include "fpga/fpga_io_manager.h"
#include "logger/check.h"

beamedge::FPGA_IOManagerBase::FPGA_IOManagerBase(const std::string &device_filename)
{
    this->fd = -1;
    RUNTIME_CHECK(this->Open(device_filename), "fpga", " Cannot open device file: " + device_filename);
}

beamedge::FPGA_IOManagerBase::FPGA_IOManagerBase()
{
    this->fd = -1;
    this->device_filename = "";
}

beamedge::FPGA_IOManagerBase::~FPGA_IOManagerBase()
{
    this->Close();
}

void beamedge::FPGA_IOManagerBase::Close() noexcept
{
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        if (this->IsOpen())
        {
            ::close(this->fd);
            this->fd = -1;
            this->device_filename = "";
        }
    }
}

std::string beamedge::FPGA_IOManagerBase::GetDeviceFilename() const
{
    return this->device_filename;
}

bool beamedge::FPGA_IOManagerBase::Open(const std::string &device_filename) noexcept
{
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        if (this->IsOpen())
        {
            if (device_filename == this->device_filename)
            {
                return true;
            }
            this->Close();
        }
        this->device_filename = device_filename;
        this->fd = ::open(device_filename.c_str(), this->OpenFlags()); /* For FPGA */
        if (!this->IsOpen())
        {
            this->Close();
            return false;
        }
        return this->OperationAfterOpened();
    }
}

bool beamedge::FPGA_IOManagerBase::IsOpen() const
{
    return this->fd >= 0;
}

/* --------------------------------- FPGA IO Manager For Devices --------------------------------- */

beamedge::FPGA_IOManagerForDevice::FPGA_IOManagerForDevice()
{
    this->is_mmapped = false;
}

beamedge::FPGA_IOManagerForDevice::FPGA_IOManagerForDevice(const std::string &device_filename)
{
    this->is_mmapped = false;
    this->fd = -1;
    RUNTIME_CHECK(this->Open(device_filename), "fpga", " Cannot open device file: " + device_filename);
}

beamedge::FPGA_IOManagerForDevice::~FPGA_IOManagerForDevice()
{
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        this->MemoryUnmap();
    }
}

int beamedge::FPGA_IOManagerForDevice::OpenFlags()
{
    return (O_RDWR | O_SYNC);
}

bool beamedge::FPGA_IOManagerForDevice::OperationAfterOpened()
{
    return this->MemoryMap();
}

bool beamedge::FPGA_IOManagerForDevice::MemoryMap()
{
    if (this->IsOpen() && !this->is_mmapped)
    {
        this->mmap_base = ::mmap(0, __XDMA_AXI_LITE_MMAP_SIZE__, PROT_READ | PROT_WRITE, MAP_SHARED, this->fd, 0);
        RUNTIME_CHECK(this->mmap_base != MAP_FAILED, "fpga", " Failed to map with mmap size = " + std::to_string(__XDMA_AXI_LITE_MMAP_SIZE__));
        this->is_mmapped = true;
        return true;
    }
    return false;
}

bool beamedge::FPGA_IOManagerForDevice::MemoryUnmap()
{
    if (this->is_mmapped && this->mmap_base != MAP_FAILED)
    {
        ::munmap(this->mmap_base, __XDMA_AXI_LITE_MMAP_SIZE__);
        this->is_mmapped = false;
        this->mmap_base = nullptr;
        return true;
    }
    return false;
}

bool beamedge::FPGA_IOManagerForDevice::RegisterIO(uint32_t *io_value, uint32_t absolute_address, bool is_read)
{
    RUNTIME_CHECK(this->IsOpen(), "fpga", " FPGA device file is not opened.");
    PARAM_CHECK(io_value != nullptr, "fpga", " iovalue is NULL.");
    PARAM_CHECK(absolute_address % sizeof(uint32_t) == 0 &&
                    absolute_address <= __XDMA_AXI_LITE_MMAP_SIZE__ - sizeof(uint32_t),
                "fpga", " register address out of mapped range.");
    uint8_t *_mmap_base;
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        _mmap_base = (uint8_t *)this->mmap_base;
    }
    try
    {
        volatile uint32_t *reg_addr = (volatile uint32_t *)(_mmap_base + absolute_address);
        if (is_read)
        {
            *io_value = ltohl(*reg_addr);
        }
        else
        {
            *reg_addr = htoll(*io_value);
        }
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "fpga", " Memory operating failed.");
    }
    return true;
}

bool beamedge::FPGA_IOManagerForDevice::RegisterListIO(std::vector<uint32_t> *io_value_list, const std::vector<uint32_t> &absolute_address_list, bool is_read)
{
    RUNTIME_CHECK(this->IsOpen(), "fpga", " FPGA device file is not opened.");
    PARAM_CHECK(io_value_list != nullptr, "fpga", " iovalue is NULL.");
    PARAM_CHECK(is_read || io_value_list->size() == absolute_address_list.size(), "fpga", " io_value_list.size() != absolute_address_list.size()");
    int register_numer = absolute_address_list.size();
    if (is_read)
        io_value_list->resize(register_numer);
    uint8_t *_mmap_base;
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        _mmap_base = (uint8_t *)this->mmap_base;
    }
    try
    {
        for (int i = 0; i < register_numer; i++)
        {
            PARAM_CHECK(absolute_address_list[i] % sizeof(uint32_t) == 0 &&
                            absolute_address_list[i] <= __XDMA_AXI_LITE_MMAP_SIZE__ - sizeof(uint32_t),
                        "fpga", " register address out of mapped range.");
            volatile uint32_t *reg_addr = (volatile uint32_t *)(_mmap_base + absolute_address_list[i]);
            if (is_read)
            {
                (*io_value_list)[i] = ltohl(*reg_addr);
            }
            else
            {
                *reg_addr = htoll((*io_value_list)[i]);
            }
        }
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "fpga", " Memory operating failed.");
    }
    return true;
}

/* --------------------------------- FPGA IO Manager For Memories --------------------------------- */

beamedge::FPGA_IOManagerForMemory::FPGA_IOManagerForMemory()
{
    this->fd = -1;
}

beamedge::FPGA_IOManagerForMemory::FPGA_IOManagerForMemory(const std::string &device_filename)
{
    this->fd = -1;
    RUNTIME_CHECK(this->Open(device_filename), "fpga", " Cannot open device file: " + device_filename);
}

beamedge::FPGA_IOManagerForMemory::~FPGA_IOManagerForMemory()
{
    this->fd = -1;
}

int beamedge::FPGA_IOManagerForMemory::OpenFlags()
{
    return (O_RDWR);
}

bool beamedge::FPGA_IOManagerForMemory::OperationAfterOpened()
{
    return true;
}

bool beamedge::FPGA_IOManagerForMemory::BufferIO(void *source, uint32_t absolute_address, uint32_t transferBytes, bool is_read)
{
    RUNTIME_CHECK(this->IsOpen(), "fpga", " FPGA device file is not opened.");
    PARAM_CHECK(source != nullptr, "fpga", " source is NULL.");
    /* Seek to offset relative to AXI-Full base address in FPGA */
    int io_bytes;
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        off_t current_offset = ::lseek(this->fd, absolute_address, SEEK_SET);
        RUNTIME_CHECK(static_cast<uint64_t>(current_offset) == absolute_address && current_offset >= 0 && current_offset != (off_t)-1, "fpga", " Seek error.");
        if (is_read)
        {
            io_bytes = ::read(this->fd, source, transferBytes);
        }
        else
        {
            io_bytes = ::write(this->fd, source, transferBytes);
        }
    }
    return static_cast<uint64_t>(io_bytes) == transferBytes;
}

/* --------------------------------- FPGA IO Manager For Interrupt --------------------------------- */

beamedge::FPGA_IOManagerForInterrput::FPGA_IOManagerForInterrput()
{
    this->fd = -1;
}

beamedge::FPGA_IOManagerForInterrput::FPGA_IOManagerForInterrput(const std::string &device_filename)
{
    this->fd = -1;
    RUNTIME_CHECK(this->Open(device_filename), "fpga", " Cannot open device file: " + device_filename);
}

bool beamedge::FPGA_IOManagerForInterrput::SetTimeout(uint32_t timeout_ms)
{
    if (timeout_ms < 1)
    {
        timeout_ms = 1; /* set min timeout to 1 ms */
    }
    else if (timeout_ms > 1000)
    {
        timeout_ms = 1000; /* set max timeout to 1 s */
    }

    this->timeout_ms = timeout_ms;
    return true;
}

beamedge::FPGA_IOManagerForInterrput::~FPGA_IOManagerForInterrput()
{
    this->fd = -1;
}

int beamedge::FPGA_IOManagerForInterrput::OpenFlags()
{
    return (O_RDONLY);
}

bool beamedge::FPGA_IOManagerForInterrput::OperationAfterOpened()
{
    return true;
}

bool beamedge::FPGA_IOManagerForInterrput::ReadEvent(uint32_t *read_value)
{
    RUNTIME_CHECK(this->IsOpen(), "fpga", " FPGA device file is not opened.");
    *read_value = 0;
    fd_set read_fds;
    FD_ZERO(&read_fds);
    timeval timeout;
    timeout.tv_sec = 0;
    timeout.tv_usec = this->timeout_ms * 1000; /* timeout = timeout_ms ms */
    {
        std::lock_guard<std::mutex> lock(this->mut); /* LOCK */
        FD_SET(this->fd, &read_fds);
        int select_result = ::select(this->fd + 1, &read_fds, nullptr, nullptr, &timeout); /* wait for interrupt */
        RUNTIME_CHECK(select_result >= 0, "fpga", " Select error (return -1).");
        if (select_result == 0) /* timeout */
        {
            *read_value = 0; /* indicate no interrupt */
            return true;     /* return true for timeout */
        }
        RUNTIME_CHECK(FD_ISSET(this->fd, &read_fds), "fpga", " No interrupt detected after select.");
        int io_bytes = ::read(this->fd, read_value, sizeof(uint32_t)); /* read interrupt event (1: interrupt detected, 0: no interrupt) */
        return static_cast<uint64_t>(io_bytes) == sizeof(uint32_t);
    }
}
