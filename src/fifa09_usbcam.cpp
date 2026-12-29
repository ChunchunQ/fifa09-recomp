// Two imports of the game's camera code that the ReXGlue SDK at bd833a2 does not have: there is no Xbox camera on a PC.
#include <rex/hook.h>

REX_EXPORT_STUB_RETURN(__imp__XUsbcamGetState, 0)   // 0: not connected
REX_EXPORT_STUB(__imp__XUsbcamSetConfig)
