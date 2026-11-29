#ifndef CV_LIMITS_H
#define CV_LIMITS_H
/* Hard limits from docs/ipc-contract.md section 6. */
#define CV_MAX_IMAGE_FILE   ((uint64_t)512 * 1024 * 1024)
#define CV_MAX_PIXELS       ((uint64_t)100 * 1000 * 1000)
#define CV_MAX_SIDE         30000u
#define CV_MAX_DATA_FILE    ((uint64_t)256 * 1024 * 1024)
#define CV_MAX_NESTING      512
#define CV_MAX_YAML_NODES   1000000u
#define CV_XLSX_MAX_ROWS    1048576u
#define CV_XLSX_MAX_COLS    16384u
#define CV_MAX_FILES        10000
#define CV_MAX_DEPTH        32
#define CV_LO_TIMEOUT_MS    300000u
#endif
