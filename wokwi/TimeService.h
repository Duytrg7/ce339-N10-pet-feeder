#ifndef TIME_SERVICE_H
#define TIME_SERVICE_H
// Header guard: tránh include lặp nhiều lần

#include <RtcDS1302.h>
#include <ThreeWire.h>

/*
   TimeService
   ---------------------------
   Quản lý và cung cấp thời gian cho hệ thống.

   - Nguồn chính : NTP (Internet)
   - Lưu trữ     : RTC DS1302

   Chỉ xử lý THỜI GIAN,
   không phụ thuộc Blynk hay logic cho ăn.
*/
class TimeService
{
public:
    /*
       Khởi tạo với các chân RTC DS1302
       dat : DATA, clk : CLOCK, rst : RESET
    */
    TimeService(int dat, int clk, int rst);

    /* Khởi động RTC (gọi trong setup) */
    void begin();

    /* Cấu hình NTP (gọi 1 lần) */
    void setupNTP();

    /*
       Đồng bộ thời gian từ Internet → RTC
       Gọi lặp trong loop cho đến khi sync xong
    */
    void syncFromInternet();

    /*
       Lấy thời gian hiện tại
       - Ưu tiên giờ hệ thống đã đồng bộ NTP
       - Không có NTP: dùng RTC DS1302 (phần cứng thật)
       - Bản Wokwi (WOKWI_SIM): không có RTC, chỉ dùng NTP
    */
    RtcDateTime now();

    /* true nếu thời gian hiện tại đáng tin (đã NTP, hoặc RTC có năm hợp lệ) */
    bool isValid();

private:
    // Giao tiếp 3 dây với RTC DS1302
    ThreeWire wire;

    // Đối tượng RTC DS1302
    RtcDS1302<ThreeWire> rtc;

    // Cờ đánh dấu đã đồng bộ thời gian hay chưa
    bool synced;
};

#endif
