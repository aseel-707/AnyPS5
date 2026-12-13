# libwebrtc

## add Public source implementations

- [Slice 1 string, formatting, field trial, IP/socket, and log sink exports](../../../core/libs/prx/libwebrtc/src/StringUtils.cpp) (libwebrtc) - console ABI, `std::optional` / `absl::optional` return conventions, `LogSink` virtual slot indices (slots 3, 4, 6, 7), and invalid-pointer fault behavior are unverified. Implemented from upstream WebRTC M127/M134 (`string_to_number`, `string_encode`, `media_types`, `candidate`, `h264`, `video_bitrate_allocation`, `field_trial`, `ip_address`, `socket_address`, `logging`). Closes when: compared with the console.
- [Slice 1 SDP, audio, and video data-type exports](../../../core/libs/prx/libwebrtc/src/SdpAudioFormat.cpp) (libwebrtc) - console struct layouts (`VideoFrameBuffer::storage_representation`, `SdpAudioFormat`, `SdpVideoFormat`, `AudioDecoder::ParseResult`, `AudioEncoder::ReclaimContainedEncoders`), `InlinedVector` inline capacity, and guest-pointer error handling are unverified. Implemented from upstream WebRTC M127/M134 using checked guest memory helpers. Closes when: compared with the console.
