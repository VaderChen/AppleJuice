#pragma once

#include "mf_opm_codec.hpp"

namespace x64arm::mf_opm {
inline std::span<const Anchor> system_anchors() {
    // OPM 憑證及 GRL 分別依用途旗標選用信任根。資料是公開的 X.509 名稱及 SPKI。
    // 參照公開 Windows 10 MFPlat 的媒體簽章信任表，PE 識別 49909E0A1bc000。
    struct Encoded { unsigned roles; std::string_view name, key; };
    static constexpr Encoded encoded[]{
        {0x2,
            "MFAxCzAJBgNVBAYTAlVTMQ0wCwYDVQQKEwRNU0ZUMTIwMAYDVQQDEylNaWNyb3NvZnQgQXV0aGVu"
            "dGljb2RlKHRtKSBSb290IEF1dGhvcml0eQ==",
            "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA3wi64z9uZJv1ia8olkoHjxsuiz4d/LiA"
            "aaOhztvfsI5siXYpT8pgNTmtcjLgC64pPUwW2Us8ndrF09EJySxvpsJgU0XdS9FVzQMc0llWJPPl"
            "eNgHzNizH5A/wBpxUB0tpxIIbXywhmzHuoUyB+Fhb68DxW3l1qGPNvbBC9E+aZdIcsl/pMjCSkx+"
            "odGUptfc6wVGLrgYtFcdhknbaUosIfVeD1QtWkOpen5qjlBNJVehvxsVBUN7LAWNvT0DjJMifWPq"
            "ClcFBgrbYZhlLUdJqOfmVnVcuGQIY6kwQGay+bbjNOhnMOFDC4f/yb5yEF4j8JunSGW/CYh7zXK8"
            "LnmbewIDAQAB"},
        {0x2,
            "MHAxKzApBgNVBAsTIkNvcHlyaWdodCAoYykgMTk5NyBNaWNyb3NvZnQgQ29ycC4xHjAcBgNVBAsT"
            "FU1pY3Jvc29mdCBDb3Jwb3JhdGlvbjEhMB8GA1UEAxMYTWljcm9zb2Z0IFJvb3QgQXV0aG9yaXR5",
            "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAqQK9wXDmO/JOGyifl3heMOqiqY0lX/j+"
            "lUyjt/6doiA+fFGim6KPYDJr0UJkee6sdslU2vLrnIYcj5+EZrPFa3piI9YdPN4PAZLolsS/LWaa"
            "mmgmmdA6LL8MtVgmwUbnCj44liypKDmo7EmDQuOED7uabFVhrIJ8oWAtd0zpmbRkO5pQHDEIJBSf"
            "qeeRKxjmPZhjFGBYBWWfHTdSh/en75QCxhvTv1VFs4mAvzrsVJROrv2nem10Tq8YzJYJKCEAV5Bg"
            "aTe7SxIHPFb/W/ukZgoIptKBVlfvtjteFoF3BNr2vq6Alf6wzX/WpxpyXDzKvPAIoyIwswaFybMg"
            "dxOF3wIDAQAB"},
        {0x2,
            "MF8xEzARBgoJkiaJk/IsZAEZFgNjb20xGTAXBgoJkiaJk/IsZAEZFgltaWNyb3NvZnQxLTArBgNV"
            "BAMTJE1pY3Jvc29mdCBSb290IENlcnRpZmljYXRlIEF1dGhvcml0eQ==",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEA8136gGfUWqepDCyQINA1CDx1hM23B4mc"
            "idrezsNg+pFoWp6UcSkYdnzC4MgldpQOWPoENDbm36/3gLrpWAsrk+WdBeN3IpH3NGQ8IpEdXuEJ"
            "kLwU/vx1WBnhebcHkqOuiFkI2J8HygNY/GgpbTLX0qjLS/zhC0gyT+bruK1P5FxvE5SZ25XVdduo"
            "GreUkbR3W/VIDI9qeX0UcAR9ba+Q9dpw2Ee3v5svbOcFt+ERYKx5kRR8xdam5OF+1cN+5ZLSPAC1"
            "NoLeeeFt87Vu+J8zyctSfXOYNtuLoWuilZebo97CTSb/BpZnJQbI56zk7hIzlTGZyDUITjTKeVPV"
            "tb5jMllANsClTgRNPdtbBzPkWL/vP1Nk2EJZNVf9D0V8JARNntY4dBGXIpDOaER0km/VS2+whuPH"
            "NkKg0PzBwFr5o2G5MEdxlgoWsJHAQpXvEH8oauMqH7HkzQM/d3EExyD8SQ8dRYik18t+iK2OLexF"
            "28RRBMkq/OyGnpoRl1vezlOI5uK3/ayVwihA2+8EkN+BMznZskWlI4cGpVWJMbsGLWAOQRh9Hy61"
            "l8sR6xXVJKWU7xUUif1Lc/oyW/zRMwD5WWJwBzLqLqtALXvK3SFnGzCZjxaqI6hB0bBuEZs2xN5A"
            "dJzhWGXBYB56WzjIj7sEJnzUFkDltmtsqob9AL/OwTUCAwEAAQ=="},
        {0x8,
            "MH8xCzAJBgNVBAYTAlVTMRMwEQYDVQQIEwpXYXNoaW5ndG9uMRAwDgYDVQQHEwdSZWRtb25kMR4w"
            "HAYDVQQKExVNaWNyb3NvZnQgQ29ycG9yYXRpb24xKTAnBgNVBAMTIE1pY3Jvc29mdCBDb2RlIFZl"
            "cmlmaWNhdGlvbiBSb290",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAvXfJHH8VeDjFB0MhWvvkzDvGVTH8IYmx"
            "vOcBnPuQviARVXanTQLnsvQuje+yh0ZWykfOyMNj4wgDS5YGuXAiROZLe0Q/dbe4piuRCEHvSwdZ"
            "1qQZnfbLpLuOAmVNyt4PtJAi8bVrXCL2yvk4qigLBi08GY23NV+D7d1lc4RGkp9E4olKjNWYp209"
            "6BnLRK0YC+pcX3wLw5qTaETztr+XmTByPyhZ0HDIBVd49UqCNAokwXqwZKU6bhLVA2E4uw4t/YWc"
            "1kh1ahyyouiR+rfk9Txf/clArMegQvV02Lnb1/5zdxrgxLcJsQWabeNegDh1eFK2EtN5rkP3ZafR"
            "FmRphY94OriUv0USYlpNh0jW+Bm8WQEG9RrbYCmfAT9uc/n9gEXOldeK9pIMwXNALG2qMqbxfzD4"
            "kPGuRSe5tA4wAr3GDuw8jFu2NIXPFAsMUA2p4lmRLqgBOfQsFWMEgLhA32L3/rdME6gsqWYTOGL8"
            "QHBie3V31SuOG6WZ5bm3x63qAaAle1hGUlZUosmSK1gdSFHAH/43ANHiqxDCqVnpQpluj7UeR2Z0"
            "Hph2V1cEXr0vhZPVDgufLnsmZKeGEglQY+fRx45+DjsH57vkzRpA1Hq6BVlK1tDu3JZeIkonHEXj"
            "3tqy6dND/elvwMl9H/2fkJyGIAjMdNxApymzq1hla7ECAwEAAQ=="},
        {0x2,
            "MIGIMQswCQYDVQQGEwJVUzETMBEGA1UECBMKV2FzaGluZ3RvbjEQMA4GA1UEBxMHUmVkbW9uZDEe"
            "MBwGA1UEChMVTWljcm9zb2Z0IENvcnBvcmF0aW9uMTIwMAYDVQQDEylNaWNyb3NvZnQgUm9vdCBD"
            "ZXJ0aWZpY2F0ZSBBdXRob3JpdHkgMjAxMA==",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAuQieKOTk7AZOUGizQcV76662jq+BuiJE"
            "H2U0aUy+cEAX8hZ74nn9hu0NOfQbqK2SkB7LPXaPWtm1kRAuPAWNim0kVOcf7Vatg7RQnBWlF3SI"
            "WSD8CMWEdtNo1G8oeM5cuPNQkET/42NfvqGaLJYVBNYH/h6EIeBCMRHEKDaUz1CkYp7J1qtxALJb"
            "DOaW1AoklvX/xtW3G9fLtyFirxLcoV034xr7GkaYwJvA52MfKgiTAn4eao7ynxiJ5CKForGEV0D/"
            "9Q7Yb5zt4kUxAc0X6X+wgUXjqiFAJqFyqqdPPAEFfu6DWLFeBmOZYpF4grcNkwwkarQb2yfsX5UE"
            "P5NKMPWXGLOn+RmnkzMdAcjbIlJc1yXJRvmi+4dZQ76bYrGNLYZEGkaseGF+MAn6ronEQSoiZgOR"
            "OUWcx4sMqMoNL/tS6gz3YzMjnf6wH61n1qdQA8YEcGO1LLGGWkO3+675biluISFBJgaMycPusMKF"
            "k6G5hdnmMmxLTD/WXaPltZ13w5zAVbd0AOO4OKuDl1DhmkIkHcbAozDRGlrIUjT3c/HHGB8zrXrs"
            "y0Fg8yOUIMJIRaxcUcYugMLidxW9hYftNp2Wke4AtaNw7J/jjYBog3a6r11wUiIW4mb7urPFwvc+"
            "L3emyt7BpsZITMM3USPTJ9e4TnCW8KFEdq94z5rhZhMCAwEAAQ=="},
        {0x4,
            "MHUxKzApBgNVBAsTIkNvcHlyaWdodCAoYykgMTk5OSBNaWNyb3NvZnQgQ29ycC4xHjAcBgNVBAsT"
            "FU1pY3Jvc29mdCBDb3Jwb3JhdGlvbjEmMCQGA1UEAxMdTWljcm9zb2Z0IFRlc3QgUm9vdCBBdXRo"
            "b3JpdHk=",
            "MIHfMA0GCSqGSIb3DQEBAQUAA4HNADCByQKBwQCpqoNYbbXTDEtbgJDlww8oDH49PCTFKVZjjO7H"
            "g0rYjCXTDtMSt+GGcnSni/sPBellwZvYVsKT8PvpWkiFfZWq3wGGtzMzRlbLW3rEr6CWUzrp+zt4"
            "wUMMx24cL9FV8RmyP/jWoMcklTvIRSVvRTpGT9Ini8dQdcaAXg2ZeGF3OcGzD50SnMS7MnuySyaq"
            "TsAysCoTIb7tJPR9DeqqinrSi02XtU1kuvtG3Wlvmg7MU3eqbq4g1iGYadlGuWQy1BcCAwEAAQ=="},
        {0x4,
            "MIGQMQswCQYDVQQGEwJVUzETMBEGA1UECBMKV2FzaGluZ3RvbjEQMA4GA1UEBxMHUmVkbW9uZDEe"
            "MBwGA1UEChMVTWljcm9zb2Z0IENvcnBvcmF0aW9uMTowOAYDVQQDEzFNaWNyb3NvZnQgVGVzdGlu"
            "ZyBSb290IENlcnRpZmljYXRlIEF1dGhvcml0eSAyMDEw",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAleOowbmcJlSwme8mH6wexzCAu/U/8uS7"
            "+P4GagqmiLy0jEXgcFUZiLQFy7XBofrUfMJCUwecVFaol+CUab4TJO/liimcptArL4qm6HlELovq"
            "yb64VIZTvgckNFQVIiABe4pG+9KRB5UJsFYRzHay0B9EeVI0KOxPScLLYdOG3OSjflWen+4Qb8/h"
            "Pfi3hHmiO40csIF85EQH5M5GsJiDjYeP5fWuQHrx7T2bmnxK0bnDlAV73Nq4ztwebM/Znjfvw1o2"
            "e5CGRdz2Lsrd7t4n2XSaafXZXQktRUHMt8KC1CqMFiWSlz2UTokzflsDVM2wg6COQbeHjdkFY1L2"
            "7uZOE51UzUn+44s7UJtIu7LlktSroMUQrz6xRSE0kNytuff+Ia7uUFh6OuWq2OOC1s9tTckVrJwx"
            "F6UWp0L22hJ4p2aQ7PzNAWP/8A664c3w22uaD/YPBAEJvJ/Ot2xRcFcIG/95mlJduqwU5TtnzyxS"
            "3ieaNANuJUiwGXT8TZjCS4yS4YiuSCqrq80UTbZhDqEJjyzbRa99O4FWCMk7Qbdkn10uEn+5aSkf"
            "UkVKI8avtrI4cp0IM//Qz4m26m6FRJQ+kVnr7569m5waRwNOoheW+mIL6FO2TuPoKnNZ4hO4+Fp+"
            "xuIK3UpDzMN3O3oxBArBhJY6Y24aPgoMJbh+tVIMuasCAwEAAQ=="},
        {0x40,
            "MCcxJTAjBgNVBAMTHE1TIFByb3RlY3RlZCBNZWRpYSBUZXN0IFJvb3Q=",
            "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAvKyv8Svph38xCZRjD0gwEsFr6n4O/Fi4"
            "yJDzx3GfQbW7KeODRzW/Qt56nMFtElCUBh5yG2/4wCB/322thA8Iu5o/k1idkx8FtkCrh4x/qk8D"
            "PX36azu8++DEJrAXPrZ+zJ0ImHVmejSvGJs9LM782UNZkZfzkzJVt9oyitreaCbDDG9+q0NM9cAK"
            "Iv1bR6eplkYXUp+7Ox2FCpDNgYEFNCvKQ8KQdVdNYVHA1tJkjEEhB75cgkpPlFEIdSK5rrlIKPfH"
            "hgYEC3AR8M3NoHnTzpzFNnxXm7bfW4O+YWviWNLZhY1+4aRGV0Zh+d9Pgrmsj9Lf72CC7BJyvxTS"
            "CsyvPwIDAQAB"},
        {0x20,
            "MEYxRDBCBgNVBAMTO01pY3Jvc29mdCBEaWdpdGFsIE1lZGlhIEF1dGhvcml0eSAyMDA1IGZvciBw"
            "cmV2aWV3IHJlbGVhc2Vz",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAw/9Rn3V25lxbbG67tQdgYm4GV0BhETFy"
            "QGalzpRRnXAgYfzjxDpJu2aQ1b+Ur+tQa5DzrlQy8BqKsO+wZKfMXtztpvjaD/BDCoS2WsdGobTY"
            "EIy3SST1/G96TNEjJDPiVU7Jd4JIwI/9qficGJxaI8YI5ozVyReVTkJPo18/NkkBK6Kh7EyE/8GC"
            "6bHy6Ddzuqd5WvhaQh/ckEZl3OdPyLO5UBwmfyt+lnkPFw7JUeiL7B6dQlwt5JB3IuboQRJlOAp5"
            "0SglXme3mzk/djcvs4ggTjZf9+lSIYtdaUzwFGv/6tTopegjZOeqznPo9d8ldToERoAjIa/JI8Mi"
            "smMde2Nk+pX+4WGR680vh1XGHfF7RNq9c2/+5YRlaXha6DXTWok5aEh7tJiQ2p/BZuh9VnLqn3Nk"
            "eivQtPNA8ANyJvagxQC3IcxLm14XVqHam0Wzth4wDf/IXxNZAUelerUZUGKP/Riropp8xe+DzVof"
            "AP3I6FSlua7HVbXFchlqNw0VpXNsG5x3LaNLiMM45pBEWBxU8u4jBIq6t9X+7yLANxY9z+bU41yw"
            "iMWvyoUK32dc214GNBKyYqkS0KHiWYS8X+v/AZT0mos4jf08XsAsMQYrNdVvBL0bPynOVRE3hf+q"
            "AAd4710IDpEf80Mhh68K13hhQUKVI/J06nSTgxh6R88CAwEAAQ=="},
        {0x20,
            "MDExLzAtBgNVBAMTJk1pY3Jvc29mdCBEaWdpdGFsIE1lZGlhIEF1dGhvcml0eSAyMDA1",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAvP020y8cfLrGBFjyqzCj8X3UuYPvctsA"
            "nM/mXwzxRL5iIl0vd1B81oU5/nqumR7Is/nHPMAijcen+e2H6EGs5C3ygE4Ui7T1JQuUjW+0KYLP"
            "5p7995/luCi3NmsvbQCkSb94gU+oBpQz0NVXIKhyi/7X9WMsjUTpYP4v9Tm2JQaeBMNNlS7VIgUw"
            "SkEiYQ1aJPDfY2x/2NL2nvNedue0vbuVifIK1E5zvZF+RhA9J0lCdInE6Kqjp0B3haJ/RibMxsDL"
            "w/K4gSGju2jz4uV+9HxxB+vBCvXcA4xRC+nHE3PBNJ6r0o5mWBGldEHL0tnkdIDwictFmJbX2wgV"
            "pZhEbOIjeFaTvBIqhUzCn9FZF6EWECX6570UGlb0Tjlv9WOiVsULfJ/W8LBoFRxrNnFx+DmDdiNU"
            "91W8FuMMvCGL3m3p65Q9VEDD0yCwr5a758O4nfvu3JtxU4MNmp+ms9IWrOrIgB2NJCQ8gpFGPEly"
            "kLppj7p6MN32pvE9aOU37RpDUo8Z1xpSUozYD7JkKKWrpw4EomeqZQtmb/aWspBfpeyum7O5hFNt"
            "vF++ZHA25u4d0X61iuShN+jbPo/C/erp4190tJT8oCBuj9OWFGv79WrYEiY2lV8cdRatGOUMmsU3"
            "dOwMw2cET9bapoCW0SY3E716DyGJKzOzGJs7N/3kURcCAwEAAQ=="},
        {0x400,
            "MIGUMQswCQYDVQQGEwJVUzETMBEGA1UECBMKV2FzaGluZ3RvbjEQMA4GA1UEBxMHUmVkbW9uZDEe"
            "MBwGA1UEChMVTWljcm9zb2Z0IENvcnBvcmF0aW9uMT4wPAYDVQQDEzVNaWNyb3NvZnQgRGV2ZWxv"
            "cG1lbnQgUm9vdCBDZXJ0aWZpY2F0ZSBBdXRob3JpdHkgMjAxNA==",
            "MIICIjANBgkqhkiG9w0BAQEFAAOCAg8AMIICCgKCAgEAwg9/bUm7OfBNlD/o+03F6zvhKFq5iSpG"
            "fqXDMycdgok/6zOhh2rq6IK52sOdd9E1wMuDNnKmVxkSvBXiyDx7g2I0FNWrtt42i6FacaZRlqcG"
            "M7MiHRRiU8Klr5pAyr4sSFSZ5yqTaKdpGQuZaTvBsqyulNxfq34Cyt48p3SmjBCg5a62nDXvg4sQ"
            "5ZcqupFrmmpFldnQVHGOZT/EilPKHjhHCunQQYSl2h5mAWUE5lBbdzX1tC4pMgzGv19h7jIgt3w5"
            "+RH6/2Be/sZp9G8eHe0dBudlHpoRLmNEBl8xQxcz6aMmgtRLgxJP0qEmAyVI4Tq9hPWK1bRuGuhx"
            "IA5FUwFnreMea+iy5Kv99TuOumevWYTMXHXQnapccsQmNqKsMkxqsfgzF0TSp31w7utwlJq86roc"
            "EEtjWzjd0iVFBLLws1p8CwqOIUBkNxFNlmlFM+STg575s7UcKwVx6m3M50i2tt6AUBDKSTizWQVw"
            "Tr2eiAIiWGSJ60DasS0takCIXSPDPtD11beQiihUOWKixcaxv3TNhpX5RWvM8gfqrFzTNveierW0"
            "clMqBj7DN5RYWLFKcbtczZyyrxCa2UM2PlKFGedCKJERjIznu9/myFUIc3Xzlg2Gt9LlBrLAilSo"
            "YXcgfWzR/rpo80VKrxGE64Z9LwTzVOog/9XbPSUCcIcCAwEAAQ=="},
    };
    static const auto anchors = [] {
        std::vector<Anchor> result;
        result.reserve(std::size(encoded));
        for (const auto& item : encoded) result.push_back(decode_anchor(item.roles, item.name, item.key));
        return result;
    }();
    return anchors;
}
}
