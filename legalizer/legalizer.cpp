#include "legalizer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace std;

static const double EPS = 1e-3;

namespace
{

struct FreeIvl
{
    double x0, x1;
};

//行自由区间 = [start.x, end.x] − 宏障碍(与行带面积相交者, 裁剪到行内, 合并)
vector<FreeIvl> computeFreeIvls(const SiteRow &r, const vector<Module *> &terms)
{
    vector<pair<double, double>> obs;
    for (Module *t : terms)
    {
        if ((double)t->ll.y < (double)r.start.y + r.height - EPS &&
            (double)t->ll.y + t->height > (double)r.start.y + EPS)
        {
            double x0 = max((double)t->ll.x, (double)r.start.x);
            double x1 = min((double)t->ll.x + t->width, (double)r.end.x);
            if (x1 > x0 + EPS) obs.push_back({x0, x1});
        }
    }
    sort(obs.begin(), obs.end());
    vector<FreeIvl> out;
    double cur = r.start.x;
    for (const auto &o : obs)
    {
        if (o.first > cur + EPS)
            out.push_back({cur, min(o.first, (double)r.end.x)});
        cur = max(cur, o.second);
    }
    if ((double)r.end.x > cur + EPS)
        out.push_back({cur, (double)r.end.x});
    return out;
}

//在缝隙 [gap0, gap1] 内求与 site 网格对齐、且距目标 tx 最近的可行左端点。
//直接算出可行格点序号区间 [kLo, kHi]，避免"吸附后只 ±1 格修正"带来的错位。
bool nearestAlignedX(double gap0, double gap1, double width, double tx,
                     double startX, double step, double &outX)
{
    if (gap1 - gap0 < width - EPS) return false;
    const double kLo = std::ceil((gap0 - startX) / step - 1e-9);
    const double kHi = std::floor((gap1 - width - startX) / step + 1e-9);
    if (kLo > kHi) return false;
    double k = std::floor((tx - startX) / step + 0.5);
    k = std::max(kLo, std::min(kHi, k));
    const double cand = startX + k * step;
    if (cand < gap0 - EPS || cand + width > gap1 + EPS) return false;
    outX = cand;
    return true;
}

//在该行找距 tx 最近的可行位置; pv 为该行已放置单元(x 有序)
//缝隙 = 自由区间内 [prevEnd, 下一单元起点] 及尾缝隙 [最后单元终点, 区间终点]
//返回位置已吸附到 site 网格(约束 2), 并保证仍在缝隙内(约束 3/4)
bool bestSlot(const SiteRow &row, const vector<FreeIvl> &fiv, const vector<Module *> &pv,
              double width, double tx, double &outX)
{
    double best = 1e30, bx = 0;
    const double startX = (double)row.start.x;
    const double step = row.step;
    for (const FreeIvl &iv : fiv)
    {
        if (iv.x1 - iv.x0 < width - EPS) continue;
        //二分定位本区间内的已放置单元(它们是 pv 的连续切片)
        auto b = lower_bound(pv.begin(), pv.end(), iv.x0,
                             [](const Module *m, double v) { return m->ll.x < v; });
        auto e = upper_bound(b, pv.end(), iv.x1,
                             [](double v, const Module *m) { return v < m->ll.x; });
        double prevEnd = iv.x0;
        for (auto it = b; it != e; ++it)
        {
            double cand;
            if (nearestAlignedX(prevEnd, (double)(*it)->ll.x, width, tx, startX, step, cand))
            {
                const double d = fabs(cand - tx);
                if (d < best) { best = d; bx = cand; }
            }
            prevEnd = (double)(*it)->ll.x + (*it)->width;
            //缝隙左端已越过目标且已有候选, 更远的缝隙只会更差
            if (prevEnd > tx + best + EPS && best < 1e30) break;
        }
        double cand;
        if (nearestAlignedX(prevEnd, iv.x1, width, tx, startX, step, cand))
        {
            const double d = fabs(cand - tx);
            if (d < best) { best = d; bx = cand; }
        }
    }
    if (best < 1e30) { outX = bx; return true; }
    return false;
}

} // namespace

Legalizer::Stats Legalizer::legalize(PlaceData *db, bool verbose)
{
    Stats S;
    if (!db || db->SiteRows.empty())
        throw std::invalid_argument("[Legalizer] 无 SiteRows，无法合法化");

    const size_t NR = db->SiteRows.size();
    // 行搜索按 SiteRows 的存储顺序上下扩展，要求其按底边 y 递增排列。
    for (size_t i = 1; i < NR; ++i)
        if ((double)db->SiteRows[i].start.y < (double)db->SiteRows[i - 1].start.y)
            throw std::invalid_argument("[Legalizer] SiteRows 必须按底边 y 递增排列");
    const double rowH = db->SiteRows[0].height;   // 仅用于溢出堆放区
    const double rowW = db->SiteRows[0].end.x - db->SiteRows[0].start.x;

    // 用二分按实际底边 y 定位起始行，不再假设所有行等高、等间距。
    auto nearestRow = [&](double ty) -> int
    {
        size_t lo = 0, hi = NR;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if ((double)db->SiteRows[mid].start.y < ty) lo = mid + 1;
            else hi = mid;
        }
        if (lo == 0) return 0;
        if (lo >= NR) return (int)NR - 1;
        const double up = (double)db->SiteRows[lo].start.y;
        const double dn = (double)db->SiteRows[lo - 1].start.y;
        return (fabs(up - ty) < fabs(ty - dn)) ? (int)lo : (int)lo - 1;
    };

    //---- 1. 每行自由区间 ----
    vector<vector<FreeIvl>> freeI(NR);
    for (size_t i = 0; i < NR; i++)
        freeI[i] = computeFreeIvls(db->SiteRows[i], db->Terminals);

    //---- 2. 每行已放置单元(x 有序), 支持二分插入 ----
    vector<vector<Module *>> placed(NR);

    //---- 3. 单元按初始 x 升序(Abacus 经典处理顺序) ----
    vector<Module *> cells = db->Nodes;
    sort(cells.begin(), cells.end(),
         [](const Module *a, const Module *b) { return a->ll.x < b->ll.x; });

    //溢出堆放区(核心区上方), 正常不会触发(利用率仅 33%)
    double minX = 1e30, maxY = -1e30;
    for (const SiteRow &r : db->SiteRows)
    {
        minX = min(minX, (double)r.start.x);
        maxY = max(maxY, (double)r.start.y + r.height);
    }
    size_t overCol = 0, overRow = 0;

    for (Module *m : cells)
    {
        const double tx = m->ll.x, ty = m->ll.y;
        const int r0 = nearestRow(ty);

        double bestCost = 1e30;
        int bestRow = -1;
        double bestX = 0;

        //---- 行搜索: 从 r0 上下交替扩展; 双向 y 代价都不可能更优即停 ----
        for (int k = 0;; k++)
        {
            bool alive = false;
            if (r0 + k < (int)NR)
            {
                double yCost = fabs((double)db->SiteRows[r0 + k].start.y - ty);
                if (yCost < bestCost)
                {
                    alive = true;
                    double x;
                    if (bestSlot(db->SiteRows[r0 + k], freeI[r0 + k], placed[r0 + k], m->width, tx, x))
                    {
                        double cost = yCost + fabs(x - tx);
                        if (cost < bestCost) { bestCost = cost; bestRow = r0 + k; bestX = x; }
                    }
                }
            }
            if (k > 0 && r0 - k >= 0)
            {
                double yCost = fabs((double)db->SiteRows[r0 - k].start.y - ty);
                if (yCost < bestCost)
                {
                    alive = true;
                    double x;
                    if (bestSlot(db->SiteRows[r0 - k], freeI[r0 - k], placed[r0 - k], m->width, tx, x))
                    {
                        double cost = yCost + fabs(x - tx);
                        if (cost < bestCost) { bestCost = cost; bestRow = r0 - k; bestX = x; }
                    }
                }
            }
            if (!alive) break; //两个方向都已越界或 y 代价不可能更优
        }

        if (bestRow >= 0)
        {
            const double dx = bestX - tx;
            const double dy = (double)db->SiteRows[bestRow].start.y - ty;
            // 统一写坐标入口：ll 与 center 同步，主线随后可直接用 center 导出 .pl。
            m->setLL(bestX, (double)db->SiteRows[bestRow].start.y);
            //二分插入保持该行有序
            auto &pv = placed[bestRow];
            auto it = upper_bound(pv.begin(), pv.end(), bestX,
                                  [](double v, const Module *mod) { return v < mod->ll.x; });
            pv.insert(it, m);
            S.legalized++;
            S.sumDisp += fabs(dx) + fabs(dy);
            S.sumSqDisp += dx * dx + dy * dy;
            S.maxDisp = max(S.maxDisp, fabs(dx) + fabs(dy));
        }
        else
        {
            //溢出: 堆放在核心区上方
            m->setLL(minX + (double)(overCol % 40) * (rowW / 40.0),
                     maxY + 100.0 + (double)overRow * rowH);
            if (++overCol % 40 == 0) overRow++;
            S.overflow++;
        }
    }

    if (verbose)
    {
        printf("---------- 合法化 [Tetris] ----------\n");
        printf("放置单元 : %zu / %zu (溢出 %zu)\n", S.legalized, cells.size(), S.overflow);
        printf("位移统计 : 总 %.0f, 平均 %.2f, 最大 %.0f (曼哈顿)\n",
               S.sumDisp, S.sumDisp / max<size_t>(1, S.legalized), S.maxDisp);
        printf("平方位移: 总 %.3e (均方根 %.2f)\n",
               S.sumSqDisp, sqrt(S.sumSqDisp / max<size_t>(1, S.legalized)));
        printf("-------------------------------------\n");
    }
    return S;
}
