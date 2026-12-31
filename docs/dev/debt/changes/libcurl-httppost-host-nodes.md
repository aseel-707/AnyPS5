# libcurl

## change [Guest long]

- [Guest long](../../../core/libs/prx/libcurl/Export.cpp) - on LLP64 hosts a LONG easy or multi option past the host long range reaches curl through its `_LARGE` twin (file, post and resume sizes, time value) or as its low 32 bits (HTTP and proxy auth, protocols, TLS version; an IPv6 scope above those is refused with `CURLE_BAD_FUNCTION_ARGUMENT`); other bit masks keep their sign and low 31 bits; an auth, Alt-Svc or other flag mask that would become 0 this way keeps one bit curl ignores; every other option is clamped to the host long, so a timeout in milliseconds above 24.8 days ends early. Chunk callback long return values outside the range throw `std::out_of_range`, and so do `CURLOPT_HTTPPOST` node lengths and flags, while the transfer runs.

## add Functional

- [`CURLOPT_HTTPPOST`](../../../core/libs/prx/libcurl/Export.cpp) - the guest node layout is the unverified LP64 mirror of curl 7.81.0's `struct curl_httppost`. The option copies the guest chain into host nodes that borrow every guest pointer and hands those to curl; non-callback chains are shared across `curl_easy_duphandle` while `CURLOPT_HTTPPOST` remains active until a reset, cleanup or new `CURLOPT_HTTPPOST`. `CURLFORM_STREAM` (`CURL_HTTPPOST_CALLBACK`) parts wrap each part's `userp` in a per-handle `ReadTarget` so curl's `Curl_getformdata` callback invokes the handle's current guest `CURLOPT_READFUNCTION` (or guest `fread` when unset, returning `CURL_READFUNC_ABORT` for a null stream), and callback-bearing chains are cloned per duplicate handle when `CURLOPT_HTTPPOST` remains active. Curl 7.81.0 reads the caller's nodes again on each perform, so nodes appended or changed after the option is set are not seen until it is set again.
