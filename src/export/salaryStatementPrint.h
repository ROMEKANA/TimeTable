#ifndef SALARYSTATEMENTPRINT_H
#define SALARYSTATEMENTPRINT_H

#include "printText.h"
#include "salaryCalculation.h"

class QPainter;
class QPrinter;

namespace SalaryStatementPrint
{
    void render(QPrinter *printer, QPainter &painter, const QString &teacherName, const QDate &month,
                const SalaryCalculation::Rates &rates, const SalaryCalculation::Statement &statement,
                const PrintText::Style &style);
}

#endif
