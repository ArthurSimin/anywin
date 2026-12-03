// The MSVC ABI's type_info vftable is emitted as a COMDAT in modules that have RTTI; without a CRT
// nothing would define the symbol the probe's type descriptors point at. Its contents are never
// called by these casts, so an empty table is enough (the cast code only reads the name field that
// follows the pVFTable pointer).
extern "C" {
const void *type_info_vftable[4] __asm__("??_7type_info@@6B@") = {0, 0, 0, 0};
}
