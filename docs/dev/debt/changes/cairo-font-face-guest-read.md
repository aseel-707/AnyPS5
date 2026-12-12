# libcairo

## change [FreeType font faces]

- [FreeType font faces](../../../core/libs/prx/libcairo/FontFace.cpp) follow Cairo 1.18.0 for lifetime only: `cairo_ft_font_face_create_for_ft_face` returns the cached face for the same guest `FT_Face`, `face_index` and load flags with one more reference, the face does not reference the `FT_Face`, and user data is released in reverse order after the face leaves the cache. Cairo's "zombie" face is not modelled because scaled fonts throw. A null or unreadable `FT_Face`, a null font face in user-data calls, referencing a backend-backed face during its own finalizer, or unreferenced destroying or setting user data on a face during its own finalizer call `GuestFault_nid_no_patch`. The PS5 prototypes and console behaviour are unverified.
