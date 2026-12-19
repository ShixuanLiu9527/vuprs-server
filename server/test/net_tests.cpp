#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "asio.hpp"
#include "server/net/asio_server.h"
#include "server/net/frame.h"
#include "server/test/mock_control_service.h"

static int g_failures = 0;

#define CHECK(condition)                                                         \
    do                                                                           \
    {                                                                            \
        if (!(condition))                                                        \
        {                                                                        \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << " " #condition << std::endl; \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

namespace
{
    std::array<asio::const_buffer, 3> Buffers(const beamedge::net::OutFrame &frame)
    {
        std::array<asio::const_buffer, 3> buffers{
            asio::const_buffer(frame.header.data(), frame.header.size()),
            asio::const_buffer(),
            asio::const_buffer()};
        if (frame.bytes)
        {
            buffers[1] = asio::buffer(*frame.bytes);
        }
        else
        {
            buffers[1] = asio::const_buffer(frame.data_header.data(), frame.data_header.size());
            if (frame.bf_samples)
                buffers[2] = asio::buffer(frame.bf_samples->data(), frame.bf_samples->size() * sizeof(uint32_t));
            else if (frame.scan_values)
                buffers[2] = asio::buffer(frame.scan_values->data(), frame.scan_values->size() * sizeof(uint16_t));
            else if (frame.inference_values)
                buffers[2] = asio::buffer(frame.inference_values->data(), frame.inference_values->size() * sizeof(uint32_t));
        }
        return buffers;
    }

    bool SendFrame(asio::ip::tcp::socket &socket, const beamedge::net::OutFrame &frame, asio::error_code &ec)
    {
        auto buffers = Buffers(frame);
        asio::write(socket, buffers, ec);
        return !ec;
    }

    bool ReadFrame(asio::ip::tcp::socket &socket,
                   beamedge::net::FrameHeader *header,
                   std::vector<uint8_t> *payload,
                   asio::error_code &ec)
    {
        std::array<uint8_t, beamedge::net::FRAME_HEADER_SIZE> header_bytes{};
        asio::read(socket, asio::buffer(header_bytes), ec);
        if (ec)
            return false;
        std::string error;
        if (!beamedge::net::DecodeFrameHeader(header_bytes.data(), header_bytes.size(), header, &error))
        {
            std::cerr << "decode header failed: " << error << std::endl;
            return false;
        }
        payload->assign(header->payload_bytes, 0);
        if (!payload->empty())
        {
            asio::read(socket, asio::buffer(*payload), ec);
            if (ec)
                return false;
        }
        return true;
    }

    void TestFrameCodec()
    {
        using namespace beamedge::net;
        FrameHeader header;
        header.type = MessageType::BF_DATA;
        header.flags = 0xA5A5;
        header.payload_bytes = 1234;
        header.request_id = 7;
        header.sequence = 0x1122334455667788ULL;
        header.timestamp_ns = 0x99AABBCCDDEEFF00ULL;
        auto bytes = EncodeFrameHeader(header);
        FrameHeader decoded;
        std::string error;
        CHECK(DecodeFrameHeader(bytes.data(), bytes.size(), &decoded, &error));
        CHECK(decoded.type == header.type);
        CHECK(decoded.flags == header.flags);
        CHECK(decoded.payload_bytes == header.payload_bytes);
        CHECK(decoded.request_id == header.request_id);
        CHECK(decoded.sequence == header.sequence);
        CHECK(decoded.timestamp_ns == header.timestamp_ns);

        auto bad = bytes;
        bad[0] = 'X';
        CHECK(!DecodeFrameHeader(bad.data(), bad.size(), &decoded, &error));

        bad = bytes;
        bad[4] = 9;
        CHECK(!DecodeFrameHeader(bad.data(), bad.size(), &decoded, &error));

        BfDataHeader bf;
        bf.sample_rate_millihz = 10000000;
        bf.sample_count = 8192;
        auto bf_bytes = EncodeBfDataHeader(bf);
        BfDataHeader bf_decoded;
        CHECK(DecodeBfDataHeader(bf_bytes.data(), bf_bytes.size(), &bf_decoded, &error));
        CHECK(bf_decoded.sample_rate_millihz == bf.sample_rate_millihz);
        CHECK(bf_decoded.sample_count == bf.sample_count);

        ScanDataHeader scan;
        scan.points_half = 100;
        scan.data_points = 75;
        scan.sample_rate_millihz = 10000000;
        scan.alt_min_mdeg = 15000;
        scan.min_power_mdb = -30000;
        scan.max_power_mdb = 12000;
        auto scan_bytes = EncodeScanDataHeader(scan);
        ScanDataHeader scan_decoded;
        CHECK(DecodeScanDataHeader(scan_bytes.data(), scan_bytes.size(), &scan_decoded, &error));
        CHECK(scan_decoded.points_half == scan.points_half);
        CHECK(scan_decoded.data_points == scan.data_points);
        CHECK(scan_decoded.alt_min_mdeg == scan.alt_min_mdeg);
        CHECK(scan_decoded.min_power_mdb == scan.min_power_mdb);
        CHECK(scan_decoded.max_power_mdb == scan.max_power_mdb);

        auto samples = std::make_shared<std::vector<uint32_t>>(4, 0x12345678U);
        auto bf_frame = MakeBfFrame(bf, samples, 11, NowNs());
        CHECK(bf_frame.payload_bytes == DATA_HEADER_SIZE + 4 * sizeof(uint32_t));
        FrameHeader frame_header;
        CHECK(DecodeFrameHeader(bf_frame.header.data(), bf_frame.header.size(), &frame_header, &error));
        CHECK(frame_header.type == MessageType::BF_DATA);
        CHECK(frame_header.sequence == 11);

        auto values = std::make_shared<std::vector<uint16_t>>(75, 0x1234);
        auto scan_frame = MakeScanFrame(scan, values, 12, NowNs());
        CHECK(scan_frame.payload_bytes == DATA_HEADER_SIZE + 75 * sizeof(uint16_t));
        CHECK(DecodeFrameHeader(scan_frame.header.data(), scan_frame.header.size(), &frame_header, &error));
        CHECK(frame_header.type == MessageType::SCAN_DATA);

        InferenceDataHeader inference;
        inference.tensor_length = 6;
        auto inference_bytes = EncodeInferenceDataHeader(inference);
        InferenceDataHeader inference_decoded;
        CHECK(DecodeInferenceDataHeader(inference_bytes.data(), inference_bytes.size(), &inference_decoded, &error));
        CHECK(inference_decoded.tensor_length == inference.tensor_length);
        CHECK(inference_decoded.data_format == static_cast<uint32_t>(InferenceFormat::INT32_Q31));

        auto tensor = std::make_shared<std::vector<uint32_t>>(6, 0x0FFFFFFFU);
        auto inference_frame = MakeInferenceFrame(inference, tensor, 13, NowNs());
        CHECK(inference_frame.payload_bytes == DATA_HEADER_SIZE + 6 * sizeof(uint32_t));
        CHECK(DecodeFrameHeader(inference_frame.header.data(), inference_frame.header.size(), &frame_header, &error));
        CHECK(frame_header.type == MessageType::INFERENCE_DATA);
        CHECK(frame_header.sequence == 13);
    }

    void TestLoopback()
    {
        auto service = std::make_shared<beamedge::mock::MockControlService>();
        beamedge::net::AsioServerConfig config;
        config.bind_address = "127.0.0.1";
        config.port = 0;
        beamedge::net::AsioServer server(config, service);
        std::string error;
        if (!server.Start(&error))
        {
            std::cerr << "server start failed: " << error << std::endl;
            ++g_failures;
            return;
        }
        std::thread io_thread([&]()
                              { server.Io().run(); });

        asio::io_context client_io;
        asio::ip::tcp::socket client(client_io);
        asio::error_code ec;
        const auto endpoint = asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), server.BoundPort());
        client.connect(endpoint, ec);
        if (ec)
        {
            std::cerr << "connect failed: " << ec.message() << std::endl;
            ++g_failures;
            asio::post(server.Io(), [&]()
                       { server.Stop(); });
            io_thread.join();
            return;
        }
        client.set_option(asio::ip::tcp::no_delay(true), ec);

        auto send_request = [&](uint32_t id, const std::string &json)
        {
            auto frame = beamedge::net::MakeJsonFrame(beamedge::net::MessageType::CONTROL_REQUEST, id, json);
            CHECK(SendFrame(client, frame, ec));
        };
        auto read_one = [&](beamedge::net::FrameHeader *header, std::vector<uint8_t> *payload)
        {
            return ReadFrame(client, header, payload, ec);
        };

        send_request(1, R"({"cmd":"ack","params":{}})");
        beamedge::net::FrameHeader header;
        std::vector<uint8_t> payload;
        CHECK(read_one(&header, &payload));
        CHECK(header.type == beamedge::net::MessageType::CONTROL_RESPONSE);
        CHECK(header.request_id == 1);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["cmd"].get<std::string>() == "ack");
            CHECK(response["params"]["protocol_version"].get<std::string>() == "1");
            CHECK(response["params"]["limits"]["fft_points"].get<std::string>() == "512");
            CHECK(response["params"]["limits"]["max_scan_points"].get<std::string>() == "10000");
            CHECK(response["params"]["limits"]["min_scan_alt_deg"].get<std::string>() == "1.000000");
        }

        send_request(99, R"({"cmd":"ping","params":{}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.type == beamedge::net::MessageType::CONTROL_RESPONSE);
        CHECK(header.request_id == 99);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["cmd"].get<std::string>() == "ping");
            CHECK(!response["params"]["server_time_ns"].get<std::string>().empty());
        }

        send_request(2, R"({"cmd":"validate_config","params":{"fs":"100000.0","wave_velocity":"346.0","lower_frequency":"500.0","upper_frequency":"3000.0","snapshot_window_size":"200.0","covariance_average_index":"0.8"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 2);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["band_bins"].get<std::string>() == "13");
            CHECK(std::stod(response["params"]["frequency_resolution_hz"].get<std::string>()) > 195.0);
            CHECK(!response["params"]["warnings"].get<std::string>().empty());
        }

        send_request(3, R"({"cmd":"start","params":{}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 3);
        CHECK(nlohmann::json::parse(std::string(payload.begin(), payload.end()))["ok"].get<bool>());

        for (int i = 0; i < 50 && !server.Publisher()->HasSession(); i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(server.Publisher()->HasSession());

        send_request(4, R"({"cmd":"enable_scan","params":{"points":"100","alt_min":"0.5"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 4);
        CHECK(!nlohmann::json::parse(std::string(payload.begin(), payload.end()))["ok"].get<bool>());

        send_request(5, R"({"cmd":"enable_scan","params":{"points":"100","alt_min":"1.0"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 5);
        CHECK(nlohmann::json::parse(std::string(payload.begin(), payload.end()))["ok"].get<bool>());

        send_request(60, R"({"cmd":"change_scan_taper","params":{"taper":"chebyshev","sidelobe_level_db":"35"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 60);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["taper"].get<std::string>() == "chebyshev");
            CHECK(std::stod(response["params"]["sidelobe_level_db"].get<std::string>()) == 35.0);
        }

        send_request(61, R"({"cmd":"change_beamformer","params":{"beamformer":"no_bf"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 61);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["channel"].get<std::string>() == "A1");
            CHECK(response["params"]["channel_index"].get<std::string>() == "0");
        }

        send_request(62, R"({"cmd":"change_beamformer","params":{"beamformer":"no_bf","channel":"B3"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 62);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["channel"].get<std::string>() == "B3");
            CHECK(response["params"]["channel_index"].get<std::string>() == "10");
        }

        send_request(63, R"({"cmd":"get_status","params":{}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 63);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["beamformer"].get<std::string>() == "no_bf");
            CHECK(response["params"]["no_bf_channel"].get<std::string>() == "B3");
            CHECK(response["params"]["no_bf_channel_index"].get<std::string>() == "10");
        }

        send_request(64, R"({"cmd":"change_beamformer","params":{"beamformer":"mvdr","channel":"A2"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 64);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(!response["ok"].get<bool>());
            CHECK(response["error"].get<int>() == 3);
        }

        send_request(65, R"({"cmd":"change_beamformer","params":{"beamformer":"no_bf","channel":"A9"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 65);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(!response["ok"].get<bool>());
            CHECK(response["error"].get<int>() == 3);
        }

        send_request(66, R"({"cmd":"change_beamformer","params":{"beamformer":"no_bf","channel":15}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 66);
        {
            auto response = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
            CHECK(response["ok"].get<bool>());
            CHECK(response["params"]["channel"].get<std::string>() == "B8");
            CHECK(response["params"]["channel_index"].get<std::string>() == "15");
        }

        send_request(67, R"({"cmd":"change_beamformer","params":{"beamformer":"cbf"}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 67);
        CHECK(nlohmann::json::parse(std::string(payload.begin(), payload.end()))["ok"].get<bool>());

        beamedge::net::BfDataHeader bf;
        bf.sample_rate_millihz = 10000000;
        bf.sample_count = 4;
        auto samples = std::make_shared<std::vector<uint32_t>>(4);
        (*samples)[0] = 0x00010000U;
        (*samples)[1] = 0xFFFFFFFFU;
        (*samples)[2] = 0x00000000U;
        (*samples)[3] = 0x00020000U;
        server.Publisher()->Publish(beamedge::net::MakeBfFrame(bf, samples, 100, beamedge::net::NowNs()));

        CHECK(read_one(&header, &payload));
        CHECK(header.type == beamedge::net::MessageType::BF_DATA);
        CHECK(header.sequence == 100);
        CHECK(payload.size() == beamedge::net::DATA_HEADER_SIZE + 4 * sizeof(uint32_t));
        beamedge::net::BfDataHeader bf_out;
        std::string decode_error;
        CHECK(beamedge::net::DecodeBfDataHeader(payload.data(), payload.size(), &bf_out, &decode_error));
        CHECK(bf_out.sample_count == 4);

        beamedge::net::ScanDataHeader scan;
        scan.points_half = 100;
        scan.data_points = 3;
        scan.sample_rate_millihz = 10000000;
        scan.alt_min_mdeg = 15000;
        scan.min_power_mdb = -30000;
        scan.max_power_mdb = 12000;
        auto values = std::make_shared<std::vector<uint16_t>>(3);
        (*values)[0] = 0;
        (*values)[1] = 32768;
        (*values)[2] = 65535;
        server.Publisher()->Publish(beamedge::net::MakeScanFrame(scan, values, 101, beamedge::net::NowNs()));

        CHECK(read_one(&header, &payload));
        CHECK(header.type == beamedge::net::MessageType::SCAN_DATA);
        CHECK(header.sequence == 101);
        CHECK(payload.size() == beamedge::net::DATA_HEADER_SIZE + 3 * sizeof(uint16_t));
        beamedge::net::ScanDataHeader scan_out;
        CHECK(beamedge::net::DecodeScanDataHeader(payload.data(), payload.size(), &scan_out, &decode_error));
        CHECK(scan_out.points_half == 100);
        CHECK(scan_out.data_points == 3);

        beamedge::net::InferenceDataHeader inference;
        inference.tensor_length = 5;
        auto tensor = std::make_shared<std::vector<uint32_t>>(5);
        (*tensor)[0] = 1;
        (*tensor)[1] = 2;
        (*tensor)[2] = 3;
        (*tensor)[3] = 4;
        (*tensor)[4] = 5;
        server.Publisher()->Publish(beamedge::net::MakeInferenceFrame(inference, tensor, 102, beamedge::net::NowNs()));

        CHECK(read_one(&header, &payload));
        CHECK(header.type == beamedge::net::MessageType::INFERENCE_DATA);
        CHECK(header.sequence == 102);
        CHECK(payload.size() == beamedge::net::DATA_HEADER_SIZE + 5 * sizeof(uint32_t));
        beamedge::net::InferenceDataHeader inference_out;
        CHECK(beamedge::net::DecodeInferenceDataHeader(payload.data(), payload.size(), &inference_out, &decode_error));
        CHECK(inference_out.tensor_length == 5);

        send_request(6, R"({"cmd":"stop","params":{}})");
        CHECK(read_one(&header, &payload));
        CHECK(header.request_id == 6);
        CHECK(nlohmann::json::parse(std::string(payload.begin(), payload.end()))["ok"].get<bool>());

        client.close(ec);
        asio::post(server.Io(), [&]()
                   { server.Stop(); });
        io_thread.join();
    }
}

int main()
{
    TestFrameCodec();
    TestLoopback();
    if (g_failures == 0)
    {
        std::cout << "all network tests passed." << std::endl;
        return 0;
    }
    std::cerr << g_failures << " test(s) failed." << std::endl;
    return 1;
}
