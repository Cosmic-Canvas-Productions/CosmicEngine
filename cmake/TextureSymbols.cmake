# The installed static Content SDK must coexist with a game's own decoders.
# WebP 1.6 decoder functions, DSP dispatch data (including SIMD entry
# points), the bundled Zstandard 1.5.7 decompressor and libjpeg-turbo
# 3.2.1 decoder export C names.
# Keep the aliases local to the decoder and binding translation units.
set(image_symbols
    j12copy_sample_rows j12init_1pass_quantizer j12init_2pass_quantizer j12init_color_deconverter
    j12init_d_coef_controller j12init_d_diff_controller j12init_d_main_controller j12init_d_post_controller
    j12init_inverse_dct j12init_lossless_decompressor j12init_merged_upsampler j12init_upsampler
    j16copy_sample_rows j16init_color_deconverter j16init_d_diff_controller j16init_d_main_controller
    j16init_d_post_controller j16init_lossless_decompressor j16init_upsampler jcopy_block_row
    jcopy_sample_rows jdiv_round_up jinit_1pass_quantizer jinit_2pass_quantizer jinit_arith_decoder
    jinit_color_deconverter jinit_d_coef_controller jinit_d_diff_controller jinit_d_main_controller
    jinit_d_post_controller jinit_huff_decoder jinit_input_controller jinit_inverse_dct jinit_lhuff_decoder
    jinit_lossless_decompressor jinit_marker_reader jinit_master_decompress jinit_memory_mgr
    jinit_merged_upsampler jinit_phuff_decoder jinit_upsampler jpeg_abort jpeg_abort_decompress
    jpeg_alloc_huff_table jpeg_alloc_quant_table jpeg_aritab jpeg_calc_output_dimensions jpeg_consume_input
    jpeg_CreateDecompress jpeg_crop_scanline jpeg_destroy jpeg_destroy_decompress jpeg_fill_bit_buffer
    jpeg_finish_decompress jpeg_finish_output jpeg_free_large jpeg_free_small jpeg_get_large jpeg_get_small
    jpeg_has_multiple_scans jpeg_huff_decode jpeg_idct_10x10 jpeg_idct_11x11 jpeg_idct_12x12
    jpeg_idct_13x13 jpeg_idct_14x14 jpeg_idct_15x15 jpeg_idct_16x16 jpeg_idct_1x1 jpeg_idct_2x2
    jpeg_idct_3x3 jpeg_idct_4x4 jpeg_idct_5x5 jpeg_idct_6x6 jpeg_idct_7x7 jpeg_idct_9x9 jpeg_idct_float
    jpeg_idct_ifast jpeg_idct_islow jpeg_input_complete jpeg_make_d_derived_tbl jpeg_mem_available
    jpeg_mem_init jpeg_mem_src jpeg_mem_term jpeg_natural_order jpeg_nbits_table jpeg_new_colormap
    jpeg_open_backing_store jpeg_read_header jpeg_read_icc_profile jpeg_read_raw_data jpeg_read_scanlines
    jpeg_resync_to_restart jpeg_save_markers jpeg_set_marker_processor jpeg_skip_scanlines
    jpeg_start_decompress jpeg_start_output jpeg_std_error jpeg_stdio_src jpeg12_crop_scanline
    jpeg12_idct_10x10 jpeg12_idct_11x11 jpeg12_idct_12x12 jpeg12_idct_13x13 jpeg12_idct_14x14
    jpeg12_idct_15x15 jpeg12_idct_16x16 jpeg12_idct_1x1 jpeg12_idct_2x2 jpeg12_idct_3x3 jpeg12_idct_4x4
    jpeg12_idct_5x5 jpeg12_idct_6x6 jpeg12_idct_7x7 jpeg12_idct_9x9 jpeg12_idct_float jpeg12_idct_ifast
    jpeg12_idct_islow jpeg12_read_raw_data jpeg12_read_scanlines jpeg12_skip_scanlines
    jpeg16_read_scanlines jround_up jzero_far
    ERR_getErrorString FSE_buildDTable_wksp FSE_decompress_wksp_bmi2 FSE_getErrorName FSE_isError
    FSE_readNCount FSE_readNCount_bmi2 FSE_versionNumber g_debuglevel GetColorPalette
    HUF_decompress1X_DCtx_wksp HUF_decompress1X_usingDTable HUF_decompress1X1_DCtx_wksp
    HUF_decompress1X2_DCtx_wksp HUF_decompress4X_hufOnly_wksp HUF_decompress4X_usingDTable
    HUF_getErrorName HUF_isError HUF_readDTableX1_wksp HUF_readDTableX2_wksp HUF_readStats
    HUF_readStats_wksp HUF_selectDecoder IsValidColorspace kVP8Log2Range kVP8NewRange PaletteSort
    PrepareMapToPalette ReadHuffmanCodesHelper SearchColorNoIdx VP8BitReaderSetBuffer
    VP8CheckSignature VP8Clear VP8Decode VP8DecodeMB VP8DecompressAlphaRows VP8Delete
    VP8DitherCombine8x8 VP8DspInit VP8DspInitNEON VP8DspInitSSE2 VP8DspInitSSE41 VP8EnterCritical
    VP8ExitCritical VP8FiltersInit VP8FiltersInitNEON VP8FiltersInitSSE2 VP8GetCPUInfo
    VP8GetHeaders VP8GetInfo VP8GetThreadMethod VP8HFilter16
    VP8HFilter16i VP8HFilter8 VP8HFilter8i VP8InitBitReader VP8InitClipTables VP8InitDithering
    VP8InitFrame VP8InitIoInternal VP8InitRandom VP8InitScanline VP8kabs0 VP8kclip1 VP8ksclip1
    VP8ksclip2 VP8LAddGreenToBlueAndRed VP8LAddGreenToBlueAndRed_C VP8LAddGreenToBlueAndRed_SSE
    VP8LBitReaderSetBuffer VP8LBuildHuffmanTable VP8LCheckSignature VP8LColorCacheClear
    VP8LColorCacheCopy VP8LColorCacheInit VP8LColorIndexInverseTransformAlpha
    VP8LConvertBGRAToBGR VP8LConvertBGRAToBGR_C VP8LConvertBGRAToRGB VP8LConvertBGRAToRGB_C
    VP8LConvertBGRAToRGB_SSE VP8LConvertBGRAToRGB565 VP8LConvertBGRAToRGB565_C
    VP8LConvertBGRAToRGBA VP8LConvertBGRAToRGBA_C VP8LConvertBGRAToRGBA_SSE
    VP8LConvertBGRAToRGBA4444 VP8LConvertBGRAToRGBA4444_C VP8LConvertFromBGRA
    VP8LDecodeAlphaHeader VP8LDecodeAlphaImageStream VP8LDecodeHeader VP8LDecodeImage VP8LDelete
    VP8LDoFillBitWindow VP8LDspInit VP8LDspInitAVX2 VP8LDspInitNEON VP8LDspInitSSE2
    VP8LDspInitSSE41 VP8LGetInfo VP8LHtreeGroupsFree VP8LHtreeGroupsNew VP8LHuffmanTablesAllocate
    VP8LHuffmanTablesDeallocate VP8LInitBitReader VP8LInverseTransform VP8LMapColor32b
    VP8LMapColor8b VP8LNew VP8LoadFinalBytes VP8LPredictor10_C VP8LPredictor11_C
    VP8LPredictor12_C VP8LPredictor13_C VP8LPredictor2_C VP8LPredictor3_C VP8LPredictor4_C
    VP8LPredictor5_C VP8LPredictor6_C VP8LPredictor7_C VP8LPredictor8_C VP8LPredictor9_C
    VP8LPredictors VP8LPredictorsAdd VP8LPredictorsAdd_C VP8LPredictorsAdd_SSE VP8LReadBits
    VP8LTransformColorInverse VP8LTransformColorInverse_C VP8LTransformColorInverse_SSE VP8New
    VP8ParseIntraModeRow VP8ParseProba VP8ParseQuant VP8PredChroma8 VP8PredLuma16 VP8PredLuma4
    VP8ProcessRow VP8RemapBitReader VP8ResetProba VP8SetError VP8SimpleHFilter16
    VP8SimpleHFilter16i VP8SimpleVFilter16 VP8SimpleVFilter16i VP8Status VP8StatusMessage
    VP8Transform VP8TransformAC3 VP8TransformDC VP8TransformDCUV VP8TransformUV VP8TransformWHT
    VP8VFilter16 VP8VFilter16i VP8VFilter8 VP8VFilter8i VP8YuvToArgb32_SSE2 VP8YuvToBgr32_SSE2
    VP8YuvToBgr32_SSE41 VP8YuvToBgra32_SSE2 VP8YuvToRgb32_SSE2 VP8YuvToRgb32_SSE41
    VP8YuvToRgb56532_SSE2 VP8YuvToRgba32_SSE2 VP8YuvToRgba444432_SSE2 WebPAllocateDecBuffer
    WebPAlphaReplace WebPApplyAlphaMultiply WebPApplyAlphaMultiply4444 WebPAvoidSlowMemory
    WebPCheckCropDimensions WebPConvertARGBToUV WebPConvertARGBToUV_C WebPConvertARGBToY
    WebPConvertBGR24ToY WebPConvertRGB24ToY WebPConvertRGBA32ToUV WebPConvertRGBA32ToUV_C
    WebPCopyDecBuffer WebPCopyDecBufferPixels WebPCopyPixels WebPCopyPlane
    WebPDeallocateAlphaMemory WebPDecode WebPDecodeARGB WebPDecodeARGBInto WebPDecodeBGR
    WebPDecodeBGRA WebPDecodeBGRAInto WebPDecodeBGRInto WebPDecodeRGB WebPDecodeRGBA
    WebPDecodeRGBAInto WebPDecodeRGBInto WebPDecodeYUV WebPDecodeYUVInto WebPDequantizeLevels
    WebPDispatchAlpha WebPDispatchAlphaToGreen WebPEstimateBestFilter WebPExtractAlpha
    WebPExtractGreen WebPFilters WebPFlipBuffer WebPFree WebPFreeDecBuffer WebPGetColorPalette
    WebPGetDecoderVersion WebPGetFeaturesInternal WebPGetInfo WebPGetLinePairConverter
    WebPGetWorkerInterface WebPGrabDecBuffer WebPHasAlpha32b WebPHasAlpha8b WebPIAppend
    WebPIDecGetRGB WebPIDecGetYUVA WebPIDecode WebPIDecodedArea WebPIDelete WebPINewDecoder
    WebPINewRGB WebPINewYUV WebPINewYUVA WebPInitAlphaProcessing WebPInitAlphaProcessingNEON
    WebPInitAlphaProcessingSSE2 WebPInitAlphaProcessingSSE41 WebPInitConvertARGBToYUV
    WebPInitConvertARGBToYUVNEON WebPInitConvertARGBToYUVSSE2 WebPInitConvertARGBToYUVSSE41
    WebPInitCustomIo WebPInitDecBufferInternal WebPInitDecoderConfigInternal WebPInitSamplers
    WebPInitSamplersSSE2 WebPInitSamplersSSE41 WebPInitUpsamplers WebPInitUpsamplersNEON
    WebPInitUpsamplersSSE2 WebPInitUpsamplersSSE41 WebPInitYUV444Converters
    WebPInitYUV444ConvertersSSE2 WebPInitYUV444ConvertersSSE41 WebPIoInitFromOptions
    WebPISetIOHooks WebPIUpdate WebPMalloc WebPMultARGBRow WebPMultARGBRow_C WebPMultARGBRows
    WebPMultRow WebPMultRow_C WebPMultRows WebPPackRGB WebPParseHeaders WebPRescaleNeededLines
    WebPRescalerDspInit WebPRescalerDspInitNEON WebPRescalerDspInitSSE2 WebPRescalerExport
    WebPRescalerExportRow WebPRescalerExportRowExpand WebPRescalerExportRowExpand_C
    WebPRescalerExportRowShrink WebPRescalerExportRowShrink_C WebPRescalerGetScaledDimensions
    WebPRescalerImport WebPRescalerImportRow WebPRescalerImportRowExpand
    WebPRescalerImportRowExpand_C WebPRescalerImportRowShrink WebPRescalerImportRowShrink_C
    WebPRescalerInit WebPResetDecParams WebPSafeCalloc WebPSafeFree WebPSafeMalloc
    WebPSamplerProcessPlane WebPSamplers WebPSetWorkerInterface WebPUnfilters WebPUpsamplers
    WebPValidateDecoderConfig WebPYUV444Converters WebPYuv444ToArgb_C WebPYuv444ToBgr_C
    WebPYuv444ToBgra_C WebPYuv444ToRgb_C WebPYuv444ToRgb565_C WebPYuv444ToRgba_C
    WebPYuv444ToRgba4444_C ZSTD_buildFSETable ZSTD_checkContinuity ZSTD_copyDCtx
    ZSTD_copyDDictParameters ZSTD_createDCtx ZSTD_createDCtx_advanced ZSTD_createDDict
    ZSTD_createDDict_advanced ZSTD_createDDict_byReference ZSTD_createDStream
    ZSTD_createDStream_advanced ZSTD_DCtx_getParameter ZSTD_DCtx_loadDictionary
    ZSTD_DCtx_loadDictionary_advanced ZSTD_DCtx_loadDictionary_byReference ZSTD_DCtx_refDDict
    ZSTD_DCtx_refPrefix ZSTD_DCtx_refPrefix_advanced ZSTD_DCtx_reset ZSTD_DCtx_setFormat
    ZSTD_DCtx_setMaxWindowSize ZSTD_DCtx_setParameter ZSTD_DDict_dictContent ZSTD_DDict_dictSize
    ZSTD_decodeLiteralsBlock_wrapper ZSTD_decodeSeqHeaders ZSTD_decodingBufferSize_min
    ZSTD_decompress ZSTD_decompress_usingDDict ZSTD_decompress_usingDict ZSTD_decompressBegin
    ZSTD_decompressBegin_usingDDict ZSTD_decompressBegin_usingDict ZSTD_decompressBlock
    ZSTD_decompressBlock_deprecated ZSTD_decompressBlock_internal ZSTD_decompressBound
    ZSTD_decompressContinue ZSTD_decompressDCtx ZSTD_decompressionMargin ZSTD_decompressStream
    ZSTD_decompressStream_simpleArgs ZSTD_dParam_getBounds ZSTD_DStreamInSize ZSTD_DStreamOutSize
    ZSTD_estimateDCtxSize ZSTD_estimateDDictSize ZSTD_estimateDStreamSize
    ZSTD_estimateDStreamSize_fromFrame ZSTD_findDecompressedSize ZSTD_findFrameCompressedSize
    ZSTD_frameHeaderSize ZSTD_freeDCtx ZSTD_freeDDict ZSTD_freeDStream ZSTD_getcBlockSize
    ZSTD_getDecompressedSize ZSTD_getDictID_fromDDict ZSTD_getDictID_fromDict
    ZSTD_getDictID_fromFrame ZSTD_getErrorCode ZSTD_getErrorName ZSTD_getErrorString
    ZSTD_getFrameContentSize ZSTD_getFrameHeader ZSTD_getFrameHeader_advanced ZSTD_initDStream
    ZSTD_initDStream_usingDDict ZSTD_initDStream_usingDict ZSTD_initStaticDCtx
    ZSTD_initStaticDDict ZSTD_initStaticDStream ZSTD_insertBlock ZSTD_isError ZSTD_isFrame
    ZSTD_isSkippableFrame ZSTD_loadDEntropy ZSTD_nextInputType ZSTD_nextSrcSizeToDecompress
    ZSTD_readSkippableFrame ZSTD_resetDStream ZSTD_sizeof_DCtx ZSTD_sizeof_DDict
    ZSTD_sizeof_DStream ZSTD_versionNumber ZSTD_versionString)
set(image_aliases "")
foreach(symbol IN LISTS image_symbols)
    string(APPEND image_aliases "#define ${symbol} cosmic_private_${symbol}\n")
endforeach()
file(CONFIGURE OUTPUT "${import_dir}/CosmicTextureSymbols.h" CONTENT "@image_aliases@" @ONLY)
if(MSVC)
    set(image_prefix "/FI${import_dir}/CosmicTextureSymbols.h")
else()
    set(image_prefix "-include${import_dir}/CosmicTextureSymbols.h")
endif()
