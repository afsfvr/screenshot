#include "LongStitcher.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace {

constexpr int kMaxImageRows = 30000;
constexpr int kMinTemplate = 16;
constexpr int kMinOverlap = 16;
constexpr int kMaxTemplate = 320;
constexpr double kMinMatchScore = 0.6;

int sideMargin(int cols)
{
    return std::max(2, cols / 100);
}

bool rowSimilar(const cv::Mat &a, const cv::Mat &b, int rowA, int rowB, int x0, int x1)
{
    const uchar *pa = a.ptr<uchar>(rowA);
    const uchar *pb = b.ptr<uchar>(rowB);
    long long sum = 0;
    int bad = 0;
    int count = 0;
    for (int x = x0; x < x1; x += 2) {
        const int diff = std::abs(int(pa[x]) - int(pb[x]));
        sum += diff;
        if (diff > 24)
            ++bad;
        ++count;
    }
    if (count == 0)
        return false;
    return double(sum) / count <= 3.0 && double(bad) / count <= 0.03;
}

struct Peak {
    bool ok = false;
    int y = 0;
    double score = 0.0;
    bool hasSecond = false;
    int y2 = 0;
    double score2 = 0.0;
};

void refineY(const cv::Mat &search, const cv::Mat &templ, int approx, int &y, double &score)
{
    const int pad = 6;
    const int start = std::max(0, approx - pad);
    const int end = std::min(search.rows, approx + templ.rows + pad);
    if (end - start < templ.rows)
        return;
    cv::Mat strip = search.rowRange(start, end);
    cv::Mat scores;
    cv::matchTemplate(strip, templ, scores, cv::TM_CCOEFF_NORMED);
    if (scores.empty())
        return;
    double minScore = 0.0;
    double maxScore = 0.0;
    cv::Point minLoc;
    cv::Point maxLoc;
    cv::minMaxLoc(scores, &minScore, &maxScore, &minLoc, &maxLoc);
    if (std::isfinite(maxScore)) {
        y = start + maxLoc.y;
        score = maxScore;
    }
}

Peak findPeak(const cv::Mat &search, const cv::Mat &templ)
{
    Peak peak;
    if (search.empty() || templ.empty() || search.rows < templ.rows || search.cols < templ.cols)
        return peak;

    const bool coarse = search.rows >= 160 && templ.rows >= 32;
    cv::Mat scaledSearch = search;
    cv::Mat scaledTempl = templ;
    if (coarse) {
        cv::resize(search, scaledSearch,
                   cv::Size(std::max(8, cvRound(search.cols * 0.5)),
                            std::max(8, cvRound(search.rows * 0.5))),
                   0, 0, cv::INTER_AREA);
        cv::resize(templ, scaledTempl,
                   cv::Size(std::max(8, cvRound(templ.cols * 0.5)),
                            std::max(8, cvRound(templ.rows * 0.5))),
                   0, 0, cv::INTER_AREA);
        if (scaledSearch.rows < scaledTempl.rows || scaledSearch.cols < scaledTempl.cols)
            return peak;
    }

    cv::Mat scores;
    cv::matchTemplate(scaledSearch, scaledTempl, scores, cv::TM_CCOEFF_NORMED);
    if (scores.empty())
        return peak;
    double minScore = 0.0;
    double maxScore = 0.0;
    cv::Point minLoc;
    cv::Point maxLoc;
    cv::minMaxLoc(scores, &minScore, &maxScore, &minLoc, &maxLoc);
    if (!std::isfinite(maxScore) || maxScore < 0.3)
        return peak;

    peak.ok = true;
    peak.y = maxLoc.y;
    peak.score = maxScore;

    const int exclude = std::max(2, std::min(8, scaledTempl.rows / 8));
    double second = -1.0;
    cv::Point secondLoc;
    if (scores.rows > 2 * exclude + 1) {
        for (int row = 0; row < scores.rows; ++row) {
            if (std::abs(row - maxLoc.y) <= exclude)
                continue;
            const float *values = scores.ptr<float>(row);
            for (int col = 0; col < scores.cols; ++col) {
                if (std::isfinite(values[col]) && values[col] > second) {
                    second = values[col];
                    secondLoc = cv::Point(col, row);
                }
            }
        }
    }
    if (second > 0.55 && second > maxScore - 0.12) {
        peak.hasSecond = true;
        peak.y2 = secondLoc.y;
        peak.score2 = second;
    }

    if (coarse) {
        const double scale = 0.5;
        peak.y = int(std::lround(maxLoc.y / scale));
        peak.score = maxScore;
        refineY(search, templ, peak.y, peak.y, peak.score);
        if (peak.hasSecond) {
            peak.y2 = int(std::lround(peak.y2 / scale));
            peak.score2 = second;
            refineY(search, templ, peak.y2, peak.y2, peak.score2);
        }
    }

    return peak;
}

} // namespace

LongStitcher::LongStitcher(const cv::Mat &initialBgr)
{
    if (initialBgr.empty() || initialBgr.cols < 16 || initialBgr.rows < 16)
        return;

    if (initialBgr.type() == CV_8UC3) {
        m_big = initialBgr.clone();
    } else if (initialBgr.channels() == 4) {
        cv::cvtColor(initialBgr, m_big, cv::COLOR_BGRA2BGR);
    } else if (initialBgr.channels() == 1) {
        cv::cvtColor(initialBgr, m_big, cv::COLOR_GRAY2BGR);
    } else {
        return;
    }

    cv::cvtColor(m_big, m_grayBig, cv::COLOR_BGR2GRAY);
    m_lastGray = m_grayBig.clone();
}

LongStitcher::Result LongStitcher::addFrame(const cv::Mat &frameBgr, bool preferDown)
{
    Result result;
    if (m_big.empty() || frameBgr.empty()) {
        result.detail = "初始帧无效";
        return result;
    }

    cv::Mat frame;
    if (frameBgr.type() == CV_8UC3) {
        frame = frameBgr;
    } else if (frameBgr.channels() == 4) {
        cv::cvtColor(frameBgr, frame, cv::COLOR_BGRA2BGR);
    } else if (frameBgr.channels() == 1) {
        cv::cvtColor(frameBgr, frame, cv::COLOR_GRAY2BGR);
    } else {
        result.detail = "帧格式不支持";
        return result;
    }

    if (frame.rows < 16 || frame.cols < 16) {
        ++m_failureCount;
        result.detail = "帧尺寸异常";
        return result;
    }

    if (frame.cols != m_big.cols) {
        cv::resize(frame, frame, cv::Size(m_big.cols, frame.rows), 0, 0,
                   frame.cols > m_big.cols ? cv::INTER_AREA : cv::INTER_LINEAR);
    }

    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);

    const int cols = gray.cols;
    const int x0 = sideMargin(cols);
    const int x1 = cols - std::max(8, cols / 100);
    if (x1 - x0 < 16) {
        ++m_failureCount;
        result.detail = "有效宽度不足";
        return result;
    }

    const bool sizeMatched = !m_lastGray.empty() && m_lastGray.size() == gray.size();
    bool canDetect = false;
    if (sizeMatched)
        canDetect = frameDifference(m_lastGray, gray) > 0.05;

    int top = m_frameTop;
    int bottom = m_frameBottom;
    Attempt attempt;
    bool haveAttempt = false;

    if (!m_bandsInitialized && canDetect && sizeMatched) {
        const Bands bands = detectBands(m_lastGray, gray);
        if (bands.valid && bands.top + bands.bottom > 0
            && bands.top + bands.bottom < gray.rows / 2) {
            const cv::Mat savedBig = m_big;
            const cv::Mat savedGrayBig = m_grayBig;
            const int savedContentTop = m_contentTop;
            const bool savedFooterTrimmed = m_footerTrimmed;

            m_frameTop = bands.top;
            m_frameBottom = bands.bottom;
            m_contentTop = bands.top;
            top = m_frameTop;
            bottom = m_frameBottom;
            if (bottom > 0)
                trimInitialFooter(bottom);

            Attempt first = tryMatch(gray, top, bottom, preferDown, x0, x1);
            if (!first.valid)
                first = tryMatch(gray, top, bottom, !preferDown, x0, x1);

            if (first.valid && !first.noChange) {
                attempt = first;
                haveAttempt = true;
                m_bandsInitialized = true;
                m_topCandidate = bands.top;
                m_bottomCandidate = bands.bottom;
                m_topVotes = 0;
                m_bottomVotes = 0;
            } else {
                m_big = savedBig;
                m_grayBig = savedGrayBig;
                m_contentTop = savedContentTop;
                m_frameTop = 0;
                m_frameBottom = 0;
                m_footerTrimmed = savedFooterTrimmed;
                top = m_frameTop;
                bottom = m_frameBottom;
                m_lastGray = gray.clone();
                if (first.valid) {
                    m_viewTop = first.mapTop;
                    result.status = ResultStatus::NoChange;
                    result.reason = Reason::NoError;
                    result.down = first.down;
                    result.score = first.score;
                    result.mad = first.mad;
                    result.frameTop = top;
                    result.frameBottom = bottom;
                    result.detail = first.detail;
                } else {
                    ++m_failureCount;
                    result.status = ResultStatus::Failed;
                    result.reason = first.reason;
                    result.detail = first.detail.empty() ? "未能找到可靠重叠区域" : first.detail;
                    result.frameTop = top;
                    result.frameBottom = bottom;
                }
                return result;
            }
        }
    }

    if (!haveAttempt) {
        if (m_bandsInitialized && canDetect && sizeMatched) {
            const Bands bands = detectBands(m_lastGray, gray);
            if (bands.valid) {
                updateBand(m_frameTop, m_topCandidate, m_topVotes, bands.top);
                updateBand(m_frameBottom, m_bottomCandidate, m_bottomVotes, bands.bottom);
                if (m_frameTop + m_frameBottom > gray.rows / 2) {
                    m_frameTop = std::min(m_frameTop, gray.rows / 4);
                    m_frameBottom = std::min(m_frameBottom, gray.rows / 4);
                }
            }
        }

        top = m_frameTop;
        bottom = m_frameBottom;
        const int contentRows = gray.rows - top - bottom;
        if (contentRows < 24) {
            ++m_failureCount;
            m_lastGray = gray.clone();
            result.detail = "内容区域过小";
            result.frameTop = top;
            result.frameBottom = bottom;
            return result;
        }

        attempt = tryMatch(gray, top, bottom, preferDown, x0, x1);
        if (!attempt.valid) {
            const Attempt fallback = tryMatch(gray, top, bottom, !preferDown, x0, x1);
            if (fallback.valid) {
                attempt = fallback;
            } else {
                auto priority = [](Reason reason) {
                    switch (reason) {
                    case Reason::Ambiguous:
                        return 3;
                    case Reason::LowConfidence:
                        return 2;
                    case Reason::NoOverlap:
                        return 1;
                    case Reason::InvalidFrame:
                        return 0;
                    default:
                        return -1;
                    }
                };
                Reason chosen = attempt.reason;
                std::string detail = attempt.detail;
                if (priority(fallback.reason) > priority(chosen)) {
                    chosen = fallback.reason;
                    detail = fallback.detail;
                }
                ++m_failureCount;
                m_lastGray = gray.clone();
                result.status = ResultStatus::Failed;
                result.reason = chosen;
                result.detail = detail.empty() ? "未能找到可靠重叠区域" : detail;
                result.frameTop = top;
                result.frameBottom = bottom;
                return result;
            }
        }
    }

    if (attempt.noChange) {
        m_viewTop = attempt.mapTop;
        m_lastGray = gray.clone();
        result.status = ResultStatus::NoChange;
        result.reason = Reason::NoError;
        result.down = attempt.down;
        result.score = attempt.score;
        result.mad = attempt.mad;
        result.frameTop = top;
        result.frameBottom = bottom;
        result.detail = attempt.detail;
        return result;
    }

    if (attempt.added <= 0 || m_big.rows + attempt.added > kMaxImageRows) {
        ++m_failureCount;
        m_lastGray = gray.clone();
        result.status = ResultStatus::Failed;
        result.reason = attempt.added > 0 ? Reason::TooLarge : Reason::InvalidFrame;
        result.detail = attempt.added > 0 ? "长截图已达长度上限" : "拼接增量异常";
        result.frameTop = top;
        result.frameBottom = bottom;
        return result;
    }

    if (!commit(frame, gray, top, attempt)) {
        ++m_failureCount;
        m_lastGray = gray.clone();
        result.status = ResultStatus::Failed;
        result.reason = Reason::InvalidFrame;
        result.detail = "拼接失败";
        result.frameTop = top;
        result.frameBottom = bottom;
        return result;
    }

    if (!m_bandsInitialized) {
        m_bandsInitialized = true;
        m_contentTop = 0;
        m_frameTop = 0;
        m_frameBottom = 0;
    }

    if (attempt.down)
        m_viewTop = attempt.mapTop;
    else
        m_viewTop = m_contentTop;

    m_lastGray = gray.clone();

    result.status = ResultStatus::Merged;
    result.reason = Reason::NoError;
    result.down = attempt.down;
    result.addedRows = attempt.added;
    result.frameTop = top;
    result.frameBottom = bottom;
    result.score = attempt.score;
    result.mad = attempt.mad;
    return result;
}

LongStitcher::Attempt LongStitcher::tryMatch(const cv::Mat &grayNew, int top, int bottom, bool down,
                                             int x0, int x1) const
{
    Attempt attempt;
    attempt.down = down;
    attempt.contentTop = top;

    const int rows = grayNew.rows;
    const int contentRows = rows - top - bottom;
    attempt.contentRows = contentRows;

    if (m_grayBig.empty() || contentRows < 24 || x1 - x0 < 16) {
        attempt.reason = Reason::InvalidFrame;
        attempt.detail = "内容区域异常";
        return attempt;
    }

    const int cols = x1 - x0;
    const int bigRows = m_grayBig.rows;
    if (bigRows <= m_contentTop + 8 || m_grayBig.cols < x1) {
        attempt.reason = Reason::InvalidFrame;
        attempt.detail = "拼接底图异常";
        return attempt;
    }

    const cv::Mat content = grayNew(cv::Rect(x0, top, cols, contentRows));
    const cv::Mat bigCols = m_grayBig.colRange(x0, x1);

    const int allowance = contentRows + 64;
    const int minM = m_viewTop - allowance;
    const int maxM = m_viewTop + allowance;

    bool sawAmbiguous = false;
    bool sawLow = false;
    bool sawNoOverlap = false;

    const std::vector<Candidate> candidates = buildCandidates(contentRows, down);
    std::vector<Attempt> accepted;

    for (const Candidate &cand : candidates) {
        const int s = cand.start;
        const int h = cand.height;
        if (h < kMinTemplate || s < 0 || s + h > contentRows)
            continue;

        const cv::Mat templ = content(cv::Rect(0, s, cols, h));
        cv::Scalar mean;
        cv::Scalar stddev;
        cv::meanStdDev(templ, mean, stddev);
        if (!std::isfinite(stddev[0]) || stddev[0] < 2.5)
            continue;

        long long searchTop = static_cast<long long>(minM) + s - 4;
        long long searchBottom = static_cast<long long>(maxM) + s + h + 4;
        searchTop = std::max<long long>(m_contentTop, searchTop);
        searchBottom = std::min<long long>(bigRows, searchBottom);
        if (searchBottom - searchTop < h) {
            sawNoOverlap = true;
            continue;
        }
        const cv::Mat search = bigCols.rowRange(int(searchTop), int(searchBottom));

        const Peak peak = findPeak(search, templ);
        if (!peak.ok) {
            sawNoOverlap = true;
            continue;
        }
        if (peak.score < kMinMatchScore) {
            sawLow = true;
            continue;
        }

        std::vector<std::pair<int, double>> positions;
        positions.emplace_back(peak.y, peak.score);
        if (peak.hasSecond && peak.score2 >= kMinMatchScore && peak.score2 > peak.score - 0.08)
            positions.emplace_back(peak.y2, peak.score2);

        std::vector<Attempt> localAccepted;
        for (const auto &position : positions) {
            const int mapY = int(searchTop) + position.first;
            const int mapTop = mapY - s;
            double overlap = 0.0;
            bool contained = false;

            if (down) {
                if (mapTop < m_contentTop)
                    continue;
                if (mapTop + contentRows <= bigRows) {
                    contained = true;
                    overlap = contentRows;
                } else {
                    if (mapTop >= bigRows) {
                        sawNoOverlap = true;
                        continue;
                    }
                    overlap = bigRows - mapTop;
                    if (overlap < kMinOverlap) {
                        sawNoOverlap = true;
                        continue;
                    }
                    if (s + h > overlap) {
                        sawNoOverlap = true;
                        continue;
                    }
                }
            } else {
                if (mapTop >= m_contentTop) {
                    if (mapTop + contentRows <= bigRows) {
                        contained = true;
                        overlap = contentRows;
                    } else {
                        continue;
                    }
                } else {
                    if (mapTop + contentRows > bigRows) {
                        sawNoOverlap = true;
                        continue;
                    }
                    const int prepend = m_contentTop - mapTop;
                    overlap = contentRows - prepend;
                    if (overlap < kMinOverlap) {
                        sawNoOverlap = true;
                        continue;
                    }
                    if (s < prepend) {
                        sawNoOverlap = true;
                        continue;
                    }
                }
            }

            double mad = 0.0;
            std::string verifyDetail;
            bool verified = false;
            if (contained) {
                verified = verifyOverlap(content, bigCols, 0, mapTop, contentRows, mad, verifyDetail);
            } else if (down) {
                verified = verifyOverlap(content, bigCols, 0, mapTop, int(overlap), mad, verifyDetail);
            } else {
                const int contentStart = contentRows - int(overlap);
                verified = verifyOverlap(content, bigCols, contentStart, m_contentTop, int(overlap),
                                         mad, verifyDetail);
            }

            if (!verified) {
                sawLow = true;
                continue;
            }

            Attempt item;
            item.valid = true;
            item.noChange = contained;
            item.down = down;
            item.contentTop = top;
            item.contentRows = contentRows;
            item.mapTop = mapTop;
            item.overlap = int(overlap);
            if (contained) {
                item.added = 0;
                item.detail = "画面未滚动";
            } else if (down) {
                item.added = contentRows - int(overlap);
            } else {
                item.added = m_contentTop - mapTop;
            }
            item.score = position.second;
            item.mad = mad;
            item.reason = Reason::NoError;
            localAccepted.push_back(item);
        }

        if (localAccepted.empty())
            continue;

        for (const Attempt &item : localAccepted) {
            bool duplicate = false;
            for (const Attempt &seen : accepted) {
                if (seen.noChange == item.noChange && seen.down == item.down
                    && std::abs(seen.mapTop - item.mapTop) <= 2) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                accepted.push_back(item);
        }

        if (accepted.size() > 1) {
            sawAmbiguous = true;
            break;
        }
        if (accepted.size() == 1
            && (localAccepted.size() == 1 || positions.size() == 1)) {
            return accepted.front();
        }
    }

    if (accepted.size() == 1)
        return accepted.front();

    if (sawAmbiguous) {
        attempt.reason = Reason::Ambiguous;
        attempt.detail = "页面存在重复内容，无法唯一定位";
    } else if (sawLow) {
        attempt.reason = Reason::LowConfidence;
        attempt.detail = "重叠区域差异过大或纹理不足";
    } else if (sawNoOverlap) {
        attempt.reason = Reason::NoOverlap;
        attempt.detail = "未找到重叠区域，滚动可能过快";
    } else {
        attempt.reason = Reason::NoOverlap;
        attempt.detail = "未找到可用匹配模板";
    }
    return attempt;
}

std::vector<LongStitcher::Candidate> LongStitcher::buildCandidates(int contentRows, bool down) const
{
    std::vector<Candidate> candidates;
    if (contentRows < kMinTemplate)
        return candidates;

    std::vector<int> heights;
    const int maxHeight = std::min(kMaxTemplate, std::max(48, contentRows / 3));
    const int baseHeights[] = {maxHeight, 128, 64, 32};
    for (int raw : baseHeights) {
        const int h = std::min(raw, contentRows - 8);
        if (h < kMinTemplate || h > contentRows)
            continue;
        if (std::find(heights.cbegin(), heights.cend(), h) == heights.cend())
            heights.push_back(h);
    }

    const int pad = 2;
    for (int h : heights) {
        const int maxStart = contentRows - h;
        if (maxStart < 0)
            continue;
        if (down) {
            const int first = std::min(pad, maxStart);
            const int second = std::min(std::max(pad, contentRows / 10), maxStart);
            candidates.push_back({first, h});
            if (second != first)
                candidates.push_back({second, h});
        } else {
            const int first = std::max(0, maxStart - pad);
            const int second = std::max(0, maxStart - pad - contentRows / 10);
            candidates.push_back({first, h});
            if (second != first)
                candidates.push_back({second, h});
        }
    }

    return candidates;
}

bool LongStitcher::verifyOverlap(const cv::Mat &content, const cv::Mat &big, int contentStart,
                                 int bigStart, int rows, double &mad, std::string &detail) const
{
    mad = 0.0;
    if (rows <= 0 || content.empty() || big.empty())
        return false;
    if (contentStart < 0 || contentStart + rows > content.rows)
        return false;
    if (bigStart < 0 || bigStart + rows > big.rows)
        return false;

    const int width = std::min(content.cols, big.cols);
    if (width < 16)
        return false;

    const int step = std::max(1, rows / 64);
    int sampled = 0;
    int informative = 0;
    int good = 0;
    double madSum = 0.0;

    for (int row = 0; row < rows; row += step) {
        const uchar *pc = content.ptr<uchar>(contentStart + row);
        const uchar *pb = big.ptr<uchar>(bigStart + row);
        long long sum = 0;
        double squareSum = 0.0;
        long long absSum = 0;
        int bad = 0;
        int count = 0;
        for (int x = 0; x < width; x += 2) {
            const int value = int(pc[x]);
            sum += value;
            squareSum += double(value) * value;
            const int diff = std::abs(value - int(pb[x]));
            absSum += diff;
            if (diff > 48)
                ++bad;
            ++count;
        }
        if (count < 8)
            continue;
        ++sampled;
        const double mean = double(sum) / count;
        const double variance = std::max(0.0, squareSum / count - mean * mean);
        if (variance < 9.0)
            continue;
        ++informative;
        const double rowMad = double(absSum) / count;
        const double badRatio = double(bad) / count;
        madSum += rowMad;
        if (rowMad <= 12.0 && badRatio <= 0.15)
            ++good;
    }

    const int minInformative = std::max(4, sampled / 10);
    if (informative < minInformative) {
        detail = "重叠区域纹理不足";
        return false;
    }

    mad = madSum / informative;
    if (double(good) / informative < 0.85) {
        detail = "重叠区域差异过大";
        return false;
    }
    return true;
}

LongStitcher::Bands LongStitcher::detectBands(const cv::Mat &prev, const cv::Mat &cur)
{
    Bands bands;
    if (prev.empty() || cur.empty() || prev.size() != cur.size() || prev.type() != CV_8UC1
        || cur.type() != CV_8UC1)
        return bands;

    const int rows = cur.rows;
    const int cols = cur.cols;
    if (rows < 32 || cols < 16)
        return bands;

    const int x0 = sideMargin(cols);
    const int x1 = cols - std::max(8, cols / 100);
    if (x1 - x0 < 16)
        return bands;

    const int limit = std::min(rows / 3, 320);
    int top = 0;
    while (top < limit && rowSimilar(prev, cur, top, top, x0, x1))
        ++top;
    int bottom = 0;
    while (bottom < limit && rowSimilar(prev, cur, rows - 1 - bottom, rows - 1 - bottom, x0, x1))
        ++bottom;

    if (top + bottom > rows / 2) {
        top = 0;
        bottom = 0;
    }
    if (top > rows / 4)
        top = 0;
    if (bottom > rows / 4)
        bottom = 0;

    bands.top = top;
    bands.bottom = bottom;
    bands.valid = true;
    return bands;
}

void LongStitcher::updateBand(int &value, int &candidate, int &votes, int detected)
{
    if (std::abs(detected - value) <= 2) {
        candidate = detected;
        votes = 0;
        return;
    }

    ++votes;
    if (std::abs(detected - candidate) <= 2) {
        if (votes >= 2) {
            value = detected;
            votes = 0;
        }
    } else {
        candidate = detected;
        votes = 1;
    }
}

double LongStitcher::frameDifference(const cv::Mat &prev, const cv::Mat &cur)
{
    if (prev.empty() || cur.empty() || prev.size() != cur.size())
        return 1.0;
    cv::Mat a;
    cv::Mat b;
    cv::resize(prev, a, cv::Size(64, 64), 0, 0, cv::INTER_AREA);
    cv::resize(cur, b, cv::Size(64, 64), 0, 0, cv::INTER_AREA);
    return cv::norm(a, b, cv::NORM_L1) / (64.0 * 64.0);
}

void LongStitcher::trimInitialFooter(int bottom)
{
    if (m_footerTrimmed || bottom <= 0)
        return;
    if (bottom >= m_big.rows / 3)
        return;
    if (m_big.rows - bottom <= m_contentTop + 16)
        return;

    m_big = m_big.rowRange(0, m_big.rows - bottom);
    m_grayBig = m_grayBig.rowRange(0, m_grayBig.rows - bottom);
    m_footerTrimmed = true;
}

bool LongStitcher::commit(const cv::Mat &frame, const cv::Mat &grayNew, int top,
                          const Attempt &attempt)
{
    if (attempt.added <= 0)
        return false;
    if (attempt.added > kMaxImageRows - m_big.rows)
        return false;

    const int sourceStart = attempt.down ? (top + attempt.overlap) : top;
    const int sourceRows = attempt.added;
    if (sourceStart < 0 || sourceStart + sourceRows > frame.rows
        || sourceStart + sourceRows > grayNew.rows)
        return false;

    const cv::Mat addColor = frame.rowRange(sourceStart, sourceStart + sourceRows).clone();
    const cv::Mat addGray = grayNew.rowRange(sourceStart, sourceStart + sourceRows).clone();
    if (addColor.cols != m_big.cols || addGray.cols != m_grayBig.cols)
        return false;

    cv::Mat newBig;
    cv::Mat newGray;
    if (attempt.down) {
        std::vector<cv::Mat> colorParts{m_big, addColor};
        std::vector<cv::Mat> grayParts{m_grayBig, addGray};
        cv::vconcat(colorParts, newBig);
        cv::vconcat(grayParts, newGray);
    } else {
        const int header = std::min(m_contentTop, m_big.rows);
        std::vector<cv::Mat> colorParts;
        if (header > 0)
            colorParts.push_back(m_big.rowRange(0, header));
        colorParts.push_back(addColor);
        if (header < m_big.rows)
            colorParts.push_back(m_big.rowRange(header, m_big.rows));
        cv::vconcat(colorParts, newBig);

        std::vector<cv::Mat> grayParts;
        if (header > 0)
            grayParts.push_back(m_grayBig.rowRange(0, header));
        grayParts.push_back(addGray);
        if (header < m_grayBig.rows)
            grayParts.push_back(m_grayBig.rowRange(header, m_grayBig.rows));
        cv::vconcat(grayParts, newGray);
    }

    if (newBig.empty() || newGray.empty() || newBig.size() != newGray.size())
        return false;

    m_big = newBig;
    m_grayBig = newGray;
    return true;
}
