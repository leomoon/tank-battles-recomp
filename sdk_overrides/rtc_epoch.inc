/* PS3 RTC dates use a proleptic Gregorian epoch at 0001-01-01.
 * Host timegm/_mkgmtime ranges do not cover that epoch on every platform.
 * Count days directly so the result is independent of host libc and timezone.
 */
static s32 tb_rtc_get_tick(const CellRtcDateTime* dt, CellRtcTick* tick)
{
    static const unsigned days_before_month[12] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
    };
    if (dt->year < 1 || dt->year > 9999 || dt->month < 1 || dt->month > 12 ||
        dt->day < 1 || dt->day > cellRtcGetDaysInMonth(dt->year, dt->month) ||
        dt->hour > 23 || dt->minute > 59 || dt->second > 59 ||
        dt->microsecond > 999999)
        return CELL_EINVAL;

    const u64 year = dt->year - 1;
    const u64 days = year * 365 + year / 4 - year / 100 + year / 400 +
        days_before_month[dt->month - 1] +
        (dt->month > 2 && is_leap_year(dt->year)) + dt->day - 1;
    const u64 seconds = ((days * 24 + dt->hour) * 60 + dt->minute) * 60 + dt->second;
    rtc_tick_write(tick, seconds * USEC_PER_SEC + dt->microsecond);
    return CELL_OK;
}
