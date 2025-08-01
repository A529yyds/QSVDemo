#include "QSVTask.h"
#include <iostream>
int main(int argc, char *argv[])
{
    QSVTask *task = new QSVTask();
    // int framerate = atoi(argv[1]);
    // int taskTime = atoi(argv[2]);
    int framerate = 25;
    int taskTime = 60;
    // std::cout << "argv is " << argv << " framerate set is " << framerate << std::endl;
    task->setFramerate(framerate);
    task->start();
    std::this_thread::sleep_for(std::chrono::seconds(taskTime));
    task->stop();
    return 0;
}