#ifndef OBJECTS_H
#define OBJECTS_H
#include "common.h"

class Module;
class SiteRow;
class Pin;
class Net;
class PlaceData;

class Module
{
public:
    Module()
    {
        Init();
    }
    int idx;
    string name;
    float width;
    float height;
    float area;
    //单元权重
    float weight;
    float orientation;
    bool isMacro;
    bool isFixed;
    bool isFiller;
    bool isFlipped;         // 预留：翻转/镜像状态（当前仅支持 N 朝向，恒为 false）
    vector<Pin *> modulePins;
    vector<Net *> nets;
    void Init()
    {
        idx = -1;
        center.SetZero();
        ll.SetZero();
        width = 0;
        height = 0;
        area = 0;
        //权重初始化为0
        weight = 0;
        orientation = 0;
        isMacro = false;
        isFiller = false;
        isFixed = false;
        isFlipped = false;
     }
    POS_2D center;   // 单元中心：主线的唯一真值
    POS_2D ll;       // 单元左下角：Plot / legalizer 支线使用，由下面的入口同步

    // 所有写坐标的代码都应走 setCenter / setLL，保证 center 与 ll 始终一致。
    // 用 double 做中间运算，与 writePl、placement_report 的坐标换算口径相同。
    void setCenter(double x, double y)
    {
        center.x = static_cast<float>(x);
        center.y = static_cast<float>(y);
        ll.x = static_cast<float>(x - static_cast<double>(width) * 0.5);
        ll.y = static_cast<float>(y - static_cast<double>(height) * 0.5);
    }
    void setLL(double x, double y)
    {
        ll.x = static_cast<float>(x);
        ll.y = static_cast<float>(y);
        center.x = static_cast<float>(x + static_cast<double>(width) * 0.5);
        center.y = static_cast<float>(y + static_cast<double>(height) * 0.5);
    }
    // 兼容历史代码：center 被直接改写后，用它重新推导 ll。
    void syncLLFromCenter() { setCenter(center.x, center.y); }
 
};
class SiteRow 
{
public:
    SiteRow()
    {
        bottom = 0;
        height = 0;
        step = 0;
        start.SetZero();
        end.SetZero();
    }

    double bottom;             
    double height;             
    double step;                
    POS_2D start;               
    POS_2D end;                 
};

class Pin
{
public:
    Pin()
    {
        init();
    }

    void init()
    {
        idx = -1;
        module = NULL;
        net = NULL;
        offset.SetZero();

    }
    int idx;
    Module *module;
    Net *net;
    POS_2D offset;
};

class Net
{
public:
    Net()
    {
        init();
    }
    int idx;
    //为网络增加了名称和权重
    string name;
    float weight;
    vector<Pin *> netPins;

    void init()
    {
        idx = 0;
        //网络权重初始化为1
        weight = 1;
        netPins.clear();
    }
};

#endif
