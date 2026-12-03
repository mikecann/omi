zephyr_library_named(opus_codec)
# CELT fixed-point encoder sources only (decoder, SILK, multistream, float
# analysis, and duplicate ASM entry stripped for Earshot CV1).
zephyr_library_sources(
    arm/celt_pitch_xcorr_arm_gcc.s
    bands.c
    biquad_alt.c
    celt.c
    celt_encoder.c
    celt_lpc.c
    cwrs.c
    entcode.c
    entdec.c
    entenc.c
    kiss_fft.c
    laplace.c
    lin2log.c
    log2lin.c
    mathops.c
    mdct.c
    modes.c
    opus.c
    opus_decoder.c
    opus_encoder.c
    pitch.c
    quant_bands.c
    rate.c
    repacketizer.c
    vq.c
)

zephyr_library_include_directories( ./ arm )

# Private preprocessor defines
target_compile_definitions(opus_codec PRIVATE
    ARM_MATH_CM4
    OPUS_ARM_ASM
    OPUS_ARM_INLINE_ASM
    OPUS_ARM_INLINE_EDSP
    OPUS_ARM_INLINE_MEDIA
    OPUS_ARM_MAY_HAVE_EDSP
    OPUS_ARM_PRESUME_EDSP
    OPUS_BUILD
    USE_ALLOCA
    FIXED_POINT
    DISABLE_FLOAT_API
    HAVE_CONFIG_H
    HAVE_ALLOCA_H
    HAVE_LRINT
    HAVE_LRINTF
)

# Private compile options
target_compile_options(opus_codec PRIVATE
    -fsingle-precision-constant
    # The library has a ton of warnings around array writes
    -Wno-stringop-overread
)
