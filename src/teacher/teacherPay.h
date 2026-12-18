#ifndef TEACHERPAY_H
#define TEACHERPAY_H

namespace TeacherPay
{
    // 共有の既定単価・講師の個別単価と、明細に入力する金額の上限。
    inline constexpr int Maximum = 999999;

    struct Rates
    {
        int oneOnTwo = 0;
        int oneOnOne = 0;
        int highSchool = 0;
        int transport = 0;
    };
}

#endif
