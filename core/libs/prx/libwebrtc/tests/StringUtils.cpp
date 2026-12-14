#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libwebrtc/include/ModuleStorage.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition)
        return;
    std::fprintf(stderr, "libwebrtc StringUtils test failed at line %u\n", location.line());
    std::abort();
}

template<typename TException, typename TAction>
void RequireThrows(TAction action, std::source_location location = std::source_location::current()) {
    try {
        action();
    } catch (const TException&) {
        return;
    }
    Require(false, location);
}

WebRtcStringView View(std::string_view sv) {
    return WebRtcStringView{sv.data(), sv.size()};
}

std::string ReadGuest(const WebRtcGuestString& s) {
    return std::string(WebRtcGuestStringData(s), s.size);
}

void ReleaseGuest(WebRtcGuestString& s) {
    if (s.capacity > WebRtcGuestStringInlineCapacity)
        GuestStringStorage::Deallocate(s.pointer, s.capacity + 1);
    s.reserved = 0;
    s.buffer[0] = '\0';
    s.size = 0;
    s.capacity = WebRtcGuestStringInlineCapacity;
}

void ReleaseVector(WebRtcGuestStringVector& vec) {
    if (vec.begin) {
        for (WebRtcGuestString* it = vec.begin; it != vec.end; ++it)
            ReleaseGuest(*it);
        const std::size_t bytes = static_cast<std::size_t>(vec.capacityEnd - vec.begin) * sizeof(WebRtcGuestString);
        WebRtcModuleStorage::Free(vec.begin, bytes);
        vec.begin = nullptr;
        vec.end = nullptr;
        vec.capacityEnd = nullptr;
    }
}

void TestEqualsIgnoreCase() {
    Require(_ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(View(""), View("")));
    Require(_ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(View("WebRTC-H264"), View("webrtc-h264")));
    Require(!_ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(View("opus"), View("opux")));
    Require(!_ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(View("vp8"), View("vp80")));
    const std::string upper(5000, 'A');
    const std::string lower(5000, 'a');
    Require(_ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(View(upper), View(lower)));
    RequireThrows<std::invalid_argument>([] {
        _ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(WebRtcStringView{nullptr, 3}, View("abc"));
    });
}

void TestParseSigned() {
    errno = 77;
    auto r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("42"), 10);
    Require(r.engaged && r.value == 42 && errno == 77);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("-9223372036854775808"), 10);
    Require(r.engaged && r.value == INT64_MIN);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("9223372036854775807"), 10);
    Require(r.engaged && r.value == INT64_MAX);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("0x1a"), 0);
    Require(r.engaged && r.value == 26);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("99999999999999999999999"), 10);
    Require(!r.engaged && errno == 77);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View(" 12"), 10);
    Require(!r.engaged);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View("12x"), 10);
    Require(!r.engaged);

    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View(""), 10);
    Require(!r.engaged);

    const std::string manyZeroes(1048577, '0');
    r = _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(View(manyZeroes), 10);
    Require(r.engaged && r.value == 0);
}

void TestParseFloat() {
    errno = 88;
    auto f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View("3.25"));
    Require(f.engaged && std::fabs(f.storage.value - 3.25f) < 1e-6f && errno == 88);

    f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View("-1.5e2"));
    Require(f.engaged && std::fabs(f.storage.value + 150.0f) < 1e-4f);

    f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View(" 1.5"));
    Require(f.engaged && std::fabs(f.storage.value - 1.5f) < 1e-6f);

    const std::string withNul("1.5\0extra", 9);
    f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View(withNul));
    Require(!f.engaged);

    f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View("1.0abc"));
    Require(!f.engaged);

    f = _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(View(""));
    Require(!f.engaged && errno == 88);
}

void TestTokenize() {
    WebRtcGuestStringVector fields{};
    std::size_t count = _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
        View(",alpha,,very_long_token_exceeding_inline_capacity,beta,"), ',', &fields);
    Require(count == 3);
    Require(static_cast<std::size_t>(fields.end - fields.begin) == 3);
    Require(ReadGuest(fields.begin[0]) == "alpha");
    Require(ReadGuest(fields.begin[1]) == "very_long_token_exceeding_inline_capacity");
    Require(ReadGuest(fields.begin[2]) == "beta");

    count = _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
        View(",,,"), ',', &fields);
    Require(count == 0);
    Require(fields.end == fields.begin);

    ReleaseVector(fields);

    RequireThrows<std::invalid_argument>([] {
        _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
            View("a,b"), ',', nullptr);
    });

    RequireThrows<std::invalid_argument>([] {
        WebRtcGuestStringVector huge{};
        auto* const badBegin = reinterpret_cast<WebRtcGuestString*>(static_cast<std::uintptr_t>(0x1000));
        huge.begin = badBegin;
        huge.end = badBegin + 10000000;
        huge.capacityEnd = badBegin + 10000000;
        _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
            View(""), ',', &huge);
    });

    RequireThrows<std::invalid_argument>([] {
        WebRtcGuestStringVector target{};
        const WebRtcStringView badView{reinterpret_cast<const char*>(static_cast<std::uintptr_t>(0x1000)), 400000000};
        _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
            badView, ',', &target);
    });
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestEqualsIgnoreCase();
    TestParseSigned();
    TestParseFloat();
    TestTokenize();
    std::puts("libwebrtc StringUtils tests passed");
    return 0;
}
