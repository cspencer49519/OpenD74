/* host-only: synthesis entry points mbelib-neo's decoder files reference but the transcoder never calls */
#include <stdlib.h>
#define STUB(n) int n(void); int n(void) { abort(); return 0; }
STUB(mbe_advance_subframes) STUB(mbe_dvsi_noise_skip_frame) STUB(mbe_fft_plan_alloc) STUB(mbe_floattoshort)
STUB(mbe_floattoshort_nearest) STUB(mbe_spec_frame_noise) STUB(mbe_subframe_state_adopt)
STUB(mbe_subframe_state_is_marked) STUB(mbe_synthesize_subframes)
STUB(mbe_applyAdaptiveSmoothing)
STUB(mbe_applyAdaptiveSmoothingWithRm0Limit)
STUB(mbe_golay2312Soft)
STUB(mbe_isMaxFrameRepeat)
STUB(mbe_requiresMuting)
STUB(mbe_seedComfortNoiseRng)
STUB(mbe_seedUnvoicedNoiseLcg)
STUB(mbe_synthesizeComfortNoisef)
STUB(mbe_synthesizeUniformNoisef)
STUB(mbe_synthesizeUnvoicedFFTFrom)
