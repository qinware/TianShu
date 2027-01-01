module;

#include <tianshu/numerics.hpp>

export module TianShu.Numerics;

export namespace TianShu::Numerics {
using TianShu::Numerics::Tail;
using TianShu::Numerics::Error;
using TianShu::Numerics::RootInterval;
using TianShu::Numerics::normal_quantile;
using TianShu::Numerics::gamma_probability;
using TianShu::Numerics::gamma_quantile;
using TianShu::Numerics::beta_probability;
using TianShu::Numerics::beta_quantile;
using TianShu::Numerics::student_t_probability;
using TianShu::Numerics::student_t_quantile;
using TianShu::Numerics::chi_square_probability;
using TianShu::Numerics::chi_square_quantile;
using TianShu::Numerics::bracketed_root;
}
