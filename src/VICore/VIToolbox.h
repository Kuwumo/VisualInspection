#pragma once
#include "VICoreTypes.h"

namespace vi::core::detail {
// 工具箱保存软件配置中的节点类型定义。
// 工程节点用 typeKey 引用定义，多个实例可共用同一份端口说明。
struct VIToolbox {
    // 来源信息供核心选择创建方式，和客户端展示的名称、分组及端口分开保存。
    struct Source {
        // 留空时按 typeKey 查找宿主注册的工厂。
        // 有值时按可执行文件旁 Tools 目录下的相对路径加载插件。
        std::string library;
        // 禁用的类型仍保留定义，枚举可用工具和创建节点时再检查此开关。
        bool enabled = true;
        // 配置中登记的版本。插件加载时另行检查 DLL 导出的 API 版本。
        std::string version;
    };
    // 每个类型都有一条来源记录，包括由宿主提供的类型。键在所有分组中唯一。
    std::map<std::string, Source> sources;
    // 保留数据库指定的组顺序和组内顺序，不能用 sources 的键排序代替。
    std::vector<VINodeGroupView> groups;

    // 按类型键查找原始定义，不检查工厂是否可用。返回的指针仅在所属配置快照有效期间使用。
    const VINodeTypeView* find(const std::string& key) const;
};
}
