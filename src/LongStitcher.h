#ifndef LONGSTITCHER_H
#define LONGSTITCHER_H

#include <string>
#include <vector>

#include <opencv2/core.hpp>

class LongStitcher {
public:
    enum class ResultStatus {
        Merged,
        NoChange,
        Failed
    };

    enum class Reason {
        NoError,
        NoOverlap,
        Ambiguous,
        LowConfidence,
        InvalidFrame,
        TooLarge
    };

    struct Result {
        ResultStatus status = ResultStatus::Failed;
        Reason reason = Reason::InvalidFrame;
        bool down = true;
        int addedRows = 0;
        int frameTop = 0;
        int frameBottom = 0;
        double score = 0.0;
        double mad = 0.0;
        std::string detail;
    };

    explicit LongStitcher(const cv::Mat &initialBgr);

    Result addFrame(const cv::Mat &frameBgr, bool preferDown);

    const cv::Mat &image() const { return m_big; }
    int failureCount() const { return m_failureCount; }
    bool hasFixedHeader() const { return m_contentTop > 0; }

private:
    struct Bands {
        int top = 0;
        int bottom = 0;
        bool valid = false;
    };

    struct Candidate {
        int start = 0;
        int height = 0;
    };

    struct Attempt {
        bool valid = false;
        bool noChange = false;
        bool down = true;
        int contentTop = 0;
        int contentRows = 0;
        int mapTop = 0;
        int overlap = 0;
        int added = 0;
        double score = 0.0;
        double mad = 0.0;
        Reason reason = Reason::NoOverlap;
        std::string detail;
    };

    static Bands detectBands(const cv::Mat &prev, const cv::Mat &cur);
    static void updateBand(int &value, int &candidate, int &votes, int detected);
    static double frameDifference(const cv::Mat &prev, const cv::Mat &cur);

    Attempt tryMatch(const cv::Mat &grayNew, int top, int bottom, bool down, int x0, int x1) const;
    std::vector<Candidate> buildCandidates(int contentRows, bool down) const;
    bool verifyOverlap(const cv::Mat &content, const cv::Mat &big, int contentStart, int bigStart,
                       int rows, double &mad, std::string &detail) const;
    void trimInitialFooter(int bottom);
    bool commit(const cv::Mat &frame, const cv::Mat &grayNew, int top, const Attempt &attempt);

    cv::Mat m_big;
    cv::Mat m_grayBig;
    cv::Mat m_lastGray;

    int m_contentTop = 0;
    int m_viewTop = 0;
    int m_frameTop = 0;
    int m_frameBottom = 0;
    int m_topCandidate = 0;
    int m_topVotes = 0;
    int m_bottomCandidate = 0;
    int m_bottomVotes = 0;
    bool m_bandsInitialized = false;
    bool m_footerTrimmed = false;
    int m_failureCount = 0;
};

#endif // LONGSTITCHER_H
