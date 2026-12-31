#include "SkinResolver.hpp"
#include "GbaGfx.hpp"

#include <QDir>
#include <QFileInfoList>
#include <cstdlib>
#include <iostream>

// 1 pixel out of 50 may be off by up to twice the tolerance: pngquant moved it
#define QUANTISED_SHARE 50

SkinResolver::SkinResolver(const std::string &skinBotDir, int perChannelTolerance) :
    skinBotDir_(skinBotDir),
    tolerance_(perChannelTolerance),
    nextNewId_(1),
    added_(0),
    reused_(0)
{
}

QImage SkinResolver::cropToContent(const QImage &src)
{
    return cropToOpaqueContent(src);
}

bool SkinResolver::sameImage(const QImage &a, const QImage &b) const
{
    if(a.width()!=b.width() || a.height()!=b.height())
        return false;
    int quantisedPixels=0;
    int y=0;
    while(y<a.height())
    {
        int x=0;
        while(x<a.width())
        {
            const QRgb pa=a.pixel(x,y);
            const QRgb pb=b.pixel(x,y);
            // the colour of a transparent pixel is lost by the PNG shrink
            if(qAlpha(pa)!=0 || qAlpha(pb)!=0)
            {
                const int difference=qMax(qMax(std::abs(qRed(pa)-qRed(pb)),std::abs(qGreen(pa)-qGreen(pb))),
                                          qMax(std::abs(qBlue(pa)-qBlue(pb)),std::abs(qAlpha(pa)-qAlpha(pb))));
                if(difference>tolerance_*2)
                    return false;
                if(difference>tolerance_)
                    quantisedPixels++;
            }
            x++;
        }
        y++;
    }
    return quantisedPixels*QUANTISED_SHARE<=a.width()*a.height();
}

void SkinResolver::loadExisting()
{
    QDir dir(QString::fromStdString(skinBotDir_));
    QFileInfoList list=dir.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot);
    int i=0;
    int maxId=0;
    while(i<list.size())
    {
        QString name=list.at(i).fileName();
        bool ok=false;
        int idValue=name.toInt(&ok);
        if(ok && idValue>maxId)
            maxId=idValue;
        QString trainer=list.at(i).absoluteFilePath()+"/trainer.png";
        if(QFile::exists(trainer))
        {
            QImage img(trainer);
            if(!img.isNull())
            {
                Entry e;
                e.name=name.toStdString();
                e.cropped=cropToContent(img);
                if(!e.cropped.isNull())
                    entries_.push_back(e);
            }
        }
        i++;
    }
    nextNewId_=maxId+1;
    std::cout << "SkinResolver: " << entries_.size() << " existing skins with trainer.png loaded; next new id "
              << nextNewId_ << std::endl;
}

std::string SkinResolver::resolve(const QImage &candidate)
{
    QImage cropped=cropToContent(candidate);
    if(cropped.isNull())
        return std::string();
    size_t i=0;
    while(i<entries_.size())
    {
        if(sameImage(cropped,entries_[i].cropped))
        {
            reused_++;
            return entries_[i].name;
        }
        i++;
    }
    // No match: register a new skin.
    std::string name=std::to_string(nextNewId_);
    std::string folder=skinBotDir_+"/"+name;
    if(!QDir().mkpath(QString::fromStdString(folder)) ||
       !candidate.save(QString::fromStdString(folder+"/trainer.png"),"PNG"))
    {
        std::cerr << "SkinResolver: cannot write " << folder << std::endl;
        return std::string();
    }
    nextNewId_++;
    Entry e;
    e.name=name;
    e.cropped=cropped;
    entries_.push_back(e);
    added_++;
    return name;
}

size_t SkinResolver::addedCount() const
{
    return added_;
}

size_t SkinResolver::reuseCount() const
{
    return reused_;
}
