#ifndef TEST_CERT_PATH_H
#define TEST_CERT_PATH_H

#include <string>

/**
 * @brief 解析 test/certs/ 下的证书路径
 *
 * ctest 的工作目录是 build/，相对路径 "test/certs/..." 不可达。
 * __FILE__ 在本项目 CMake 构建下展开为绝对路径（#434 验证过），
 * 从它截出项目根目录再拼证书名。build 目录可以在源码树外任意位置。
 *
 * 调用方不要用 if (parse == 0) 包住断言：路径或证书坏了应显式失败，
 * 而不是静默跳过（见 scripts/ci/check_test_validity.py 的 [2] 类）。
 */
inline std::string uvhttp_test_cert_dir() {
    static const std::string root = [] {
        std::string file(__FILE__);
        size_t unit = file.find("/test/unit/");
        return (unit == std::string::npos) ? std::string(".")
                                           : file.substr(0, unit);
    }();
    return root + "/test/certs/";
}

inline std::string uvhttp_test_cert_path(const char* name) {
    return uvhttp_test_cert_dir() + name;
}

#endif /* TEST_CERT_PATH_H */
