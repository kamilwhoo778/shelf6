#include "qr.hpp"

extern "C" {
#include "../../../third_party/qrcodegen/qrcodegen.h"
}

namespace dm {

QrCode make_qr(const std::string &text) {
	QrCode code;
	if (text.empty())
		return code;
	std::vector<uint8_t> temp(qrcodegen_BUFFER_LEN_MAX), out(qrcodegen_BUFFER_LEN_MAX);
	if (!qrcodegen_encodeText(text.c_str(), temp.data(), out.data(), qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
	                          qrcodegen_Mask_AUTO, true))
		return code;
	code.size = qrcodegen_getSize(out.data());
	code.modules.resize(static_cast<size_t>(code.size) * static_cast<size_t>(code.size));
	for (int y = 0; y < code.size; y++)
		for (int x = 0; x < code.size; x++)
			code.modules[static_cast<size_t>(y) * static_cast<size_t>(code.size) + static_cast<size_t>(x)] = qrcodegen_getModule(out.data(), x, y) ? 1 : 0;
	return code;
}

} // namespace dm
