#pragma once

#include <glm/gtc/quaternion.hpp>
#include <cmath>

namespace cosmic::animation {
// Preserve the authored XYZW summation order. A dot product at the
// hemisphere boundary can change sign under ordinary reassociation.
inline double rotationDot(glm::dquat a,glm::dquat b) {
    return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
}

// One world-space joint after applying its inverse bind. FBX keeps the
// signed axis scales separate from the dual quaternion's rigid motion.
struct DualJoint {
    glm::dquat real,dual;
    glm::dvec3 scale;

    explicit DualJoint(const glm::mat4& matrix) : DualJoint(matrix,glm::dmat3(matrix)) {}
    DualJoint(const glm::mat4& matrix,glm::dmat3 axes) {
        const auto& x=axes[0];
        const auto& y=axes[1];
        const auto& z=axes[2];
        // A collapsed ancestor can give an otherwise rotated joint
        // three nonzero columns but a zero determinant. Preserve the
        // source expansion order at the mirror boundary, where taking
        // cofactors first can reverse the chosen signed axis.
        const double determinant=-z.x*y.y*x.z+y.x*z.y*x.z+z.x*x.y*y.z
                                 -x.x*z.y*y.z-y.x*x.y*z.z+x.x*y.y*z.z;
        for (int i=0;i<3;++i) scale[i]=glm::length(axes[i]);
        if (determinant<0) {
            for (int i=0;i<3;++i) if (scale[i]!=0) {
                scale[i]=-scale[i];
                break;
            }
        }
        for (int i=0;i<3;++i) if (scale[i]!=0) axes[i]*=1./scale[i];
        // Use the same trace and diagonal tie-breaking for sheared and
        // collapsed bind frames as for ordinary rotations. A zero axis
        // stays zero and does not require an inverse.
        const double trace=x.x+y.y+z.z;
        if (trace>0) real={1+trace,y.z-z.y,z.x-x.z,x.y-y.x};
        else if (x.x>y.y && x.x>z.z) real={y.z-z.y,1+x.x-y.y-z.z,y.x+x.y,z.x+x.z};
        else if (y.y>z.z) real={z.x-x.z,y.x+x.y,1-x.x+y.y-z.z,z.y+y.z};
        else real={x.y-y.x,z.x+x.z,z.y+y.z,1-x.x-y.y+z.z};
        // ufbx retains the inverse squared magnitude of the extracted
        // rotation for non-orthogonal axes. Normalize the weighted sum
        // only once, after all joints have been accumulated.
        // Construct the dominant component directly. Folding its square
        // root into a common factor changes which side of a half turn an
        // exactly orthogonal pair selects.
        double& dominant=trace>0 ? real.w : x.x>y.y && x.x>z.z ? real.x :
                         y.y>z.z ? real.y : real.z;
        const double root=std::sqrt(dominant);
        real*=.5/root;
        dominant=.5*root;
        real/=rotationDot(real,real);
        dual=glm::dquat(0.,glm::dvec3(matrix[3])*.5)*real;
    }
};

// A single evaluator serves authored collision, mesh bounds, morphs and
// the CPU reference for GPU skinning. The source's first active influence
// picks the quaternion hemisphere, even for more than four weights.
struct DualBlend {
    explicit DualBlend(double amount) : fraction(amount) {}
    const double fraction;
    glm::dquat anchor{0,0,0,0},real{0,0,0,0},dual{0,0,0,0};
    glm::dvec3 scale{};
    glm::dmat4 linear{0.};
    double total{};

    void add(const glm::mat4& matrix,const DualJoint& joint,double weight) {
        if (!total) anchor=joint.real;
        const double signedWeight=rotationDot(anchor,joint.real)<0 ? -weight : weight;
        real+=joint.real*signedWeight;
        dual+=joint.dual*signedWeight;
        scale+=joint.scale*weight;
        if (fraction<1.) linear+=glm::dmat4(matrix)*weight;
        total+=weight;
    }
    void add(const glm::mat4& matrix,double weight) { add(matrix,DualJoint(matrix),weight); }

    glm::mat4 matrix() const {
        const double length2=glm::dot(real,real);
        auto result=glm::mat4_cast(real/std::sqrt(length2));
        for (int i=0;i<3;++i) result[i]*=scale[i]/total;
        const auto offset=(dual*glm::conjugate(real))*(2./length2);
        result[3]={offset.x,offset.y,offset.z,1.};
        if (fraction<1.) result=result*fraction+linear*((1.-fraction)/total);
        return glm::mat4(result);
    }
};

} // namespace cosmic::animation
