#include "../../include/receiver/timed_route.hpp"
static receiver::TimedRoute path;
static receiver::TimedRoute::Move move;
static receiver::TimedRoute::Point point;
extern "C" {
void clearPlan(){path.reset();}
void step(double x,double y,double ms,int strength,double gain,int limit,double dead){
    move=path.step(x,y,ms,strength,dead,gain,gain,-limit,limit,-limit,limit);
}
int dx(){return move.x;}
int dy(){return move.y;}
void sample(double x,double y,double t){point=path.route({x,y},t);}
double px(){return point.x;}
double py(){return point.y;}
double progress(){return path.phase;}
}
