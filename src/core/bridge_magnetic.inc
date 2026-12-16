// Compare neighbouring pixels across the normal to each segment. Favour a
// nearby, continuous edge and leave low-contrast stretches on the user's line.
// The outline and the committed selection use the same fitted path.
inline std::vector<double> magneticPath(const Surface &image, const std::vector<double> &points, bool close) {
    if (points.size()<4) return points;
    const int radius = int(std::clamp(option("edge-radius"), 1., 32.));
    const int count = int(points.size()/2);
    std::vector<double> result;
    int previous = 0;
    const int segments = close ? count : count-1;
    for (int i=0; i<segments; ++i) {
        const int a = 2*i, b = 2*((i+1)%count);
        const double dx = points[b]-points[a], dy = points[b+1]-points[a+1];
        const double length = std::hypot(dx,dy);
        if (length<1e-6 || !std::isfinite(length)) continue;
        const int steps = int(std::min(65536.,std::ceil(length/2)));
        const double nx = -dy/length, ny = dx/length;
        for (int k=0; k<steps; ++k) {
            const double x = points[a]+dx*k/steps, y = points[a+1]+dy*k/steps;
            double best = .035;
            int offset = 0;
            for (int r=-radius; r<=radius; ++r) {
                const double u = x+r*nx, v = y+r*ny;
                if (u<1 || v<1 || u>=image.width()-1 || v>=image.height()-1) continue;
                const auto p = image.pixel(int(u-.5*nx),int(v-.5*ny));
                const auto q = image.pixel(int(u+.5*nx),int(v+.5*ny));
                double edge = std::abs(p[3]-q[3]);
                for (int c=0; c<3; ++c) edge = std::max(edge,double(std::abs(p[c]*p[3]-q[c]*q[3])));
                const double score = edge/(1+.035*r*r+.08*std::abs(r-previous));
                if (score>best) { best=score; offset=r; }
            }
            result.push_back(x+nx*offset);
            result.push_back(y+ny*offset);
            previous=offset;
            if (result.size()>262144) return points;
        }
    }
    if (!close) result.insert(result.end(),points.end()-2,points.end());
    return result;
}
