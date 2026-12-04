if (name == "CreateMux") {
    out(arg(4));
    require(d(0) <= MF_MUX_3GP && (d(1) || d(2)));
    check(arg(3), 8);
    const auto position = memory.load(GuestAddress{arg(3)}, 64);
    auto mux = std::make_shared<mf::ContainerMux>(static_cast<mp4::Format>(d(0)), position, d(1) != 0, d(2) != 0);
    const auto pointer = make(mf::Attributes);
    object(pointer, mf::Attributes)->muxer = std::move(mux);
    put(arg(4), pointer, bits);
} else if (name == "ConfigureMuxTrack" || name == "WriteMuxSample" || name == "FinalizeMux" || name == "FlushMuxTrack") {
    const auto owner = object(arg(0), mf::Attributes);
    require(bool(owner->muxer), no_interface);
    auto& mux = *owner->muxer;
    constexpr auto bad_type = 0xc00d36b4U, bad_sample = 0xc00d36cbU;
    const auto output_buffer = [&](std::uint64_t destination, std::span<const std::uint8_t> bytes) {
        if (bytes.empty()) return;
        require(bytes.size() <= 256U * 1024U * 1024U, 0x8007000eU);
        const auto pointer = memory_buffer(static_cast<std::uint32_t>(bytes.size()), 0);
        try {
            const auto buffer = object(pointer, mf::Buffer);
            memory.write(GuestAddress{buffer->data}, bytes);
            buffer->length = buffer->maximum;
            put(destination, pointer, bits);
        } catch (...) {
            release(pointer);
            throw;
        }
    };
    if (name == "ConfigureMuxTrack") {
        const auto type = object(arg(2), mf::MediaType);
        const auto video_track = d(1) == 0;
        require(get(*type, mf::MF_MT_MAJOR_TYPE, 72).id ==
                (video_track ? mf::MFMediaType_Video : mf::MFMediaType_Audio), bad_type);
        mf::MuxTrackFormat format;
        format.subtype = get(*type, mf::MF_MT_SUBTYPE, 72).id;
        const auto number = [&](const Guid& key, std::uint32_t fallback = 0) -> std::uint32_t {
            return type->attributes.contains(key) ? static_cast<std::uint32_t>(get(*type, key, 19).scalar) : fallback;
        };
        const auto blob = [&](const Guid& key) -> std::span<const std::uint8_t> {
            if (!type->attributes.contains(key)) return {};
            return get(*type, key, 0x1011).blob;
        };
        constexpr auto sample_description = mf::guid(0x261e9d83, 0x9529, 0x4b8f, {0xa1,0x11,0x8b,0x9c,0x95,0x0a,0x81,0xa9});
        constexpr auto sample_entry = mf::guid(0x9aa7e155, 0xb64a, 0x4c1d, {0xa5,0,0x45,0x5d,0x60,0x0b,0x65,0x60});
        const auto frame = video_track ? get(*type, mf::MF_MT_FRAME_SIZE, 21).scalar : 0ULL;
        const auto width = static_cast<std::uint32_t>(frame >> 32);
        const auto height = static_cast<std::uint32_t>(frame);
        try {
            if (video_track) {
                require(width && height && width <= UINT16_MAX && height <= UINT16_MAX, bad_type);
                if (type->attributes.contains(mf::MF_MT_FRAME_RATE)) {
                    const auto fps = get(*type, mf::MF_MT_FRAME_RATE, 21).scalar;
                    if (const auto numerator = fps >> 32; numerator && static_cast<std::uint32_t>(fps)) {
                        const auto duration = mp4::timescale * std::uint64_t{static_cast<std::uint32_t>(fps)} / numerator;
                        if (duration <= UINT32_MAX) format.default_duration = static_cast<std::uint32_t>(duration);
                    }
                }
            }
            if (const auto stsd = blob(sample_description); !stsd.empty()) {
                require(stsd.size() >= 24 && stsd.size() <= 1024U * 1024U && !number(sample_entry), bad_type);
                const auto u32 = [&](std::size_t at) {
                    return (std::uint32_t{stsd[at]} << 24) | (std::uint32_t{stsd[at + 1]} << 16) |
                           (std::uint32_t{stsd[at + 2]} << 8) | stsd[at + 3];
                };
                require(u32(0) == stsd.size() && u32(4) == mf::fourcc('s','t','s','d') && u32(8) == 0, bad_type);
                const auto entries = u32(12);
                std::size_t at = 16;
                require(entries && entries <= (stsd.size() - at) / 8, bad_type);
                for (std::uint32_t index = 0; index < entries; ++index) {
                    require(stsd.size() - at >= 8, bad_type);
                    const auto size = u32(at);
                    require(size >= 8 && size <= stsd.size() - at, bad_type);
                    at += size;
                }
                require(at == stsd.size(), bad_type);
                format.description = {{stsd.begin(), stsd.end()}, width, height, video_track};
            } else if (video_track) {
                if (format.subtype == mf::h264 || format.subtype == media_guid(0x34363268U)) {
                    format.codec = mf::MuxCodec::Avc;
                    format.description = {{}, width, height, true};
                    if (const auto header = blob(mf::MF_MT_MPEG_SEQUENCE_HEADER); !header.empty()) {
                        const auto config = mf::h264_config(header);
                        format.parameters = config.parameter_sets;
                        format.nal_length = config.nal_length_size;
                        format.description = mp4::avc_description(width, height, format.parameters);
                    }
                } else {
                    require(format.subtype == media_guid(0x33363248U), bad_type);
                    format.codec = mf::MuxCodec::H263;
                    format.description = mp4::h263_description(width, height,
                        number(mf::MF_MT_MPEG2_PROFILE), number(mf::MF_MT_MPEG2_LEVEL, 45));
                }
            } else {
                const auto rate = number(mf::MF_MT_AUDIO_SAMPLES_PER_SECOND);
                const auto channels = number(mf::MF_MT_AUDIO_NUM_CHANNELS);
                require(rate && rate <= 384000 && channels && channels <= 255, bad_type);
                const auto bitrate = number(mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND);
                require(bitrate <= UINT32_MAX / 8, bad_type);
                if (format.subtype == mf::aac || format.subtype == media_guid(0xff)) {
                    format.codec = mf::MuxCodec::Aac;
                    require(!number(mf::MF_MT_AAC_PAYLOAD_TYPE), bad_type);
                    auto config = blob(mf::MF_MT_USER_DATA);
                    if (!config.empty() && format.subtype == mf::aac) {
                        require(config.size() >= 14, bad_type);
                        config = config.subspan(12);
                    }
                    std::array<std::uint8_t, 2> generated{};
                    if (config.empty()) {
                        require(format.subtype == mf::aac, bad_type);
                        constexpr std::array rates{96000U,88200U,64000U,48000U,44100U,32000U,24000U,
                            22050U,16000U,12000U,11025U,8000U,7350U};
                        const auto found = std::ranges::find(rates, rate);
                        require(found != rates.end() && (channels <= 6 || channels == 8), bad_type);
                        const auto index = static_cast<unsigned>(found - rates.begin());
                        const auto layout = channels == 8 ? 7 : channels;
                        generated = {static_cast<std::uint8_t>(0x10 | (index >> 1)),
                                     static_cast<std::uint8_t>((index << 7) | (layout << 3))};
                        config = generated;
                    }
                    require(config.size() >= 2 && config.size() <= 1024U * 1024U, bad_type);
                    format.description = mp4::mpeg_audio_description(rate, channels, 0x40, config, bitrate * 8);
                    format.default_duration = static_cast<std::uint32_t>(std::uint64_t{mp4::timescale} * 1024 / rate);
                } else if (format.subtype == media_guid(0x55)) {
                    format.codec = mf::MuxCodec::Mp3;
                    format.description = mp4::mpeg_audio_description(rate, channels, 0x6b, {}, bitrate * 8);
                    format.default_duration = static_cast<std::uint32_t>(std::uint64_t{mp4::timescale} * (rate < 32000 ? 576 : 1152) / rate);
                } else {
                    const bool wide = format.subtype == media_guid(0x7362);
                    require((wide || format.subtype == media_guid(0x7361)) && channels == 1 &&
                            rate == (wide ? 16000 : 8000), bad_type);
                    format.codec = wide ? mf::MuxCodec::AmrWide : mf::MuxCodec::Amr;
                    format.description = mp4::amr_description(wide);
                    format.default_duration = mp4::timescale / 50;
                }
            }
            mux.configure(d(1), std::move(format), bool(d(3)));
        } catch (const std::invalid_argument&) {
            throw Failure{bad_type};
        }
    } else if (name == "FlushMuxTrack") {
        try {
            mux.discard_pending(d(1));
        } catch (const std::invalid_argument&) {
            throw Failure{0xc00d36b3U};
        }
    } else if (name == "WriteMuxSample") {
        out(arg(5));
        check(arg(2), sizeof(MfMuxPacketTime));
        require(d(4) && d(4) <= 32U*1024U*1024U, bad_sample);
        const auto stamp = GuestAddress{arg(2)};
        const auto field = [&](unsigned offset, std::uint8_t width) {
            return memory.load(GuestAddress{stamp.value + offset}, width);
        };
        const auto flags = field(24, 32);
        const mf::MuxTime time{std::bit_cast<std::int64_t>(field(0, 64)), std::bit_cast<std::int64_t>(field(8, 64)),
                               field(16, 64), bool(flags & MF_MUX_CLEAN_POINT), bool(flags & MF_MUX_CLEAN_POINT_SET)};
        try {
            const auto bytes = data(arg(3), d(4));
            output_buffer(arg(5), mux.push(d(1), time, bytes));
        } catch (const std::invalid_argument&) {
            throw Failure{bad_sample};
        } catch (const std::length_error&) {
            throw Failure{0x8007000eU};
        }
    } else {
        out(arg(2));
        check(arg(1), sizeof(MfMuxPatch));
        try {
            const auto final = mux.finalize();
            output_buffer(arg(2), final.bytes);
            put(arg(1), final.patch_offset, 64);
            put(arg(1) + 8, final.patch_size, 64);
        } catch (const std::invalid_argument&) {
            throw Failure{bad_type};
        }
    }
}
