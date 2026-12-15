#ifndef BEAMEDGE_SERVER_UPDATE_SHA256_H
#define BEAMEDGE_SERVER_UPDATE_SHA256_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace beamedge
{
    namespace update
    {
        class Sha256
        {
        public:
            Sha256();
            void Update(const uint8_t *data, size_t length);
            std::string FinalHex();

            static bool HashFile(const std::string &path, std::string *hex);

        private:
            void Transform(const uint8_t block[64]);

            uint32_t state_[8];
            uint64_t bit_length_;
            uint8_t buffer_[64];
            size_t buffer_length_;
        };
    }
}

#endif
