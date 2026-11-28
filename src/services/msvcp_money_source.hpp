#pragma once
// 私有服務沿用同一份 lconv 擷取流程。Named 及 Locale 只建立建構期間的語系。
enum class MoneyLocaleSource : unsigned { Active, Classic, Named, Locale };
