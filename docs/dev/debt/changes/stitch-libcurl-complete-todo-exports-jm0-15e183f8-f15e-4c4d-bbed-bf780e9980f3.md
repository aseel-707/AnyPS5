# libcurl

## add Functional

- [`CURLOPT_HTTPPOST` `CURLFORM_STREAM`](../../../core/libs/prx/libcurl/Export.cpp) - `CURL_HTTPPOST_CALLBACK` nodes wrap each part's `userp` in a per-handle `ReadTarget` so curl's `Curl_getformdata` callback invokes the handle's current guest `CURLOPT_READFUNCTION` (or guest `fread` when unset, returning `CURL_READFUNC_ABORT` for a null stream) with the part's `userp`. When `CURLOPT_HTTPPOST` remains the active request method across `curl_easy_duphandle`, host form nodes with `CURL_HTTPPOST_CALLBACK` are cloned for the duplicate handle's `EasyContext`.
