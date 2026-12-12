// The definitions pch_instances.h declares extern: compiled once (tests/CMakeLists.txt, ls_pch_instances).
#include "pch_instances.h"

#ifdef LS_PCH_FORMAT_SINKS
template class std::__format::_Seq_sink<std::string>;
template class std::__format::_Seq_sink<std::wstring>;
#endif
