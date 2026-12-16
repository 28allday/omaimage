namespace {
namespace Imf=OPENEXR_IMF_NAMESPACE;

class ExrOutputStream : public Imf::OStream {
public:
    ExrOutputStream(QSaveFile &file) : Imf::OStream("OmaImage output"),m_file(file) {}
    void write(const char data[],int count) override {
        if (m_file.write(data,count)!=count) throw std::runtime_error("Could not write OpenEXR output.");
    }
    uint64_t tellp() override { return m_file.pos(); }
    void seekp(uint64_t pos) override { if (!m_file.seek(pos)) throw std::runtime_error("Could not seek in OpenEXR output."); }
private:
    QSaveFile &m_file;
};

QString exrString(const Imf::Header &header,const char *name) {
    const auto *attribute=header.findTypedAttribute<Imf::StringAttribute>(name);
    return attribute ? QString::fromStdString(attribute->value()) : QString();
}

struct FileProcessor {
    OCIO::ConstCPUProcessorRcPtr cpu;
    bool bounded=false;
    std::shared_ptr<const SrgbByteValues> srgbBytes{};
};

OCIO::MatrixTransformRcPtr rec709ToXyz() {
    auto m=OCIO::MatrixTransform::Create();
    const double values[]={
        .4123907992659595,.3575843393838780,.1804807884018343,0,
        .2126390058715104,.7151686787677560,.0721923153607337,0,
        .0193308187155918,.1191947797946259,.9505321522496607,0,0,0,0,1};
    m->setMatrix(values);return m;
}

OCIO::ConstProcessorRcPtr spaceProcessor(const OCIO::ConstConfigRcPtr &active,
                                        const QString &name,bool output) {
    const auto base=readConfig(ColourPipeline::defaultConfigPath());
    if (name.startsWith("Oma / "))
        return output ? base->getProcessor("oma_interchange",name.mid(6).toUtf8().constData())
                      : base->getProcessor(name.mid(6).toUtf8().constData(),"oma_interchange");
    if (!name.startsWith("Config / ")) throw std::runtime_error("Choose an OCIO file colour space.");
    const QByteArray space=name.mid(9).toUtf8();
    const char *role=active->hasRole("oma_interchange") ? "oma_interchange" : OCIO::ROLE_INTERCHANGE_SCENE;
    auto group=OCIO::GroupTransform::Create();
    if (output) {
        if (!active->hasRole("oma_interchange")) group->appendTransform(base->getProcessor("oma_interchange",role)->createGroupTransform());
        group->appendTransform(active->getProcessor(role,space.constData())->createGroupTransform());
    } else {
        group->appendTransform(active->getProcessor(space.constData(),role)->createGroupTransform());
        if (!active->hasRole("oma_interchange")) group->appendTransform(base->getProcessor(role,"oma_interchange")->createGroupTransform());
    }
    return active->getProcessor(group);
}

// File conversion and encoded layer composition must preserve integer codes.
// OCIO's default fast power/LUT optimizations can shift16-bit paint by one code,
// which division blend modes amplify. Display/View processing is independent.
FileProcessor iccProcessor(const QByteArray &bytes,bool output) {
    const auto base=readConfig(ColourPipeline::defaultConfigPath());
    const auto profile=QColorSpace::fromIccProfile(bytes);
    const char *known=nullptr;
    if (profile==QColorSpace(QColorSpace::SRgb)) known="sRGB";
    else if (profile==QColorSpace(QColorSpace::SRgbLinear)) known="Linear Rec.709";
    else if (profile==QColorSpace(QColorSpace::DisplayP3)) known="Display P3";
    if (known) {
        const auto transform = output ? base->getProcessor("oma_interchange", known)
                                      : base->getProcessor(known, "oma_interchange");
        FileProcessor result{transform->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS), false};
        if (!output && profile == QColorSpace(QColorSpace::SRgb))
            result.srgbBytes = SrgbByteValues::from(result.cpu);
        return result;
    }
    QColorSpace linearP3(QColorSpace::DisplayP3);
    linearP3.setTransferFunction(QColorSpace::TransferFunction::Linear);
    if(profile==linearP3) {
        // PSD saves of native linear stacks use this profile. OCIO 2.5's
        // ICC reader aborts on its zero-entry linear TRC. The owned P3
        // definition already has the exact primaries-to-working matrix;
        // omit its encoding curve for both linear input and output.
        const auto p3=base->getColorSpace("Display P3");
        const auto transform=p3 ? OCIO::DynamicPtrCast<const OCIO::GroupTransform>(p3->getTransform(OCIO::COLORSPACE_DIR_TO_REFERENCE)) : nullptr;
        const auto matrix=transform && transform->getNumTransforms()==2 ?
            OCIO::DynamicPtrCast<const OCIO::MatrixTransform>(transform->getTransform(1)) : nullptr;
        if(!matrix)throw std::runtime_error("The linear Display P3 colour transform is unavailable.");
        return {base->getProcessor(matrix,output ? OCIO::TRANSFORM_DIR_INVERSE:OCIO::TRANSFORM_DIR_FORWARD)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS),false};
    }
    QTemporaryFile file(QDir::tempPath()+"/oma-icc-XXXXXX.icc");
    if (!file.open() || file.write(bytes)!=bytes.size() || !file.flush())
        throw std::runtime_error("Could not prepare the embedded ICC profile for OCIO.");
    try {
        auto transform=OCIO::FileTransform::Create();
        transform->setSrc(file.fileName().toUtf8().constData());
        transform->setDirection(output ? OCIO::TRANSFORM_DIR_FORWARD : OCIO::TRANSFORM_DIR_INVERSE);
        auto matrix=rec709ToXyz();
        matrix->setDirection(output ? OCIO::TRANSFORM_DIR_FORWARD : OCIO::TRANSFORM_DIR_INVERSE);
        auto group=OCIO::GroupTransform::Create();
        if (output) { group->appendTransform(matrix);group->appendTransform(transform); }
        else { group->appendTransform(transform);group->appendTransform(matrix); }
        return {base->getProcessor(group)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS),false};
    } catch (const OCIO::Exception &) {
        // OCIO's ICC reader supports matrix/TRC profiles. For LUT and gray
        // profiles, author a 65^3 input LUT with LCMS, then process the image
        // exclusively through that OCIO processor. Output requires a named
        // RGB space when its ICC profile cannot be represented directly.
        if (output) throw std::runtime_error("This source ICC profile cannot be used for OCIO output. Choose an RGB output colour space.");
        cmsHPROFILE source=cmsOpenProfileFromMem(bytes.constData(),bytes.size());
        const auto workingBytes=QColorSpace(QColorSpace::SRgbLinear).iccProfile();
        cmsHPROFILE working=cmsOpenProfileFromMem(workingBytes.constData(),workingBytes.size());
        const bool gray=source && cmsGetColorSpace(source)==cmsSigGrayData;
        cmsHTRANSFORM transform=source && working ? cmsCreateTransform(source,gray ? TYPE_GRAY_FLT : TYPE_RGB_FLT,
            working,TYPE_RGB_FLT,INTENT_RELATIVE_COLORIMETRIC,cmsFLAGS_NOOPTIMIZE|cmsFLAGS_NOCACHE) : nullptr;
        if (source) cmsCloseProfile(source);
        if (working) cmsCloseProfile(working);
        if (!transform) throw std::runtime_error("The embedded profile is unsupported. Choose its OCIO input colour space.");
        constexpr int edge=65;
        auto lut=OCIO::Lut3DTransform::Create(edge);
        lut->setInterpolation(OCIO::INTERP_TETRAHEDRAL);
        for (int r=0;r<edge;++r) for(int g=0;g<edge;++g) for(int b=0;b<edge;++b) {
            float in[]={float(r)/(edge-1),float(g)/(edge-1),float(b)/(edge-1)},out[3];
            cmsDoTransform(transform,in,out,1);
            lut->setValue(r,g,b,out[0],out[1],out[2]);
        }
        cmsDeleteTransform(transform);
        return {base->getProcessor(lut)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS),true};
    }
}

int applyFileProcessor(void *opaque,float *rgba,int pixels) {
    auto *processor=static_cast<FileProcessor *>(opaque);
    if (pixels >= 256 && processor->srgbBytes && processor->srgbBytes->apply(rgba, pixels)) return 0;
    for(int i=0;i<pixels;++i) for(int c=0;c<3;++c)
        if (!std::isfinite(rgba[i*4+c]) || (processor->bounded && (rgba[i*4+c]<0 || rgba[i*4+c]>1))) return 1;
    // RGB only: custom OCIO transforms cannot change coverage.
    std::vector<float> rgb(size_t(pixels)*3);
    for(int i=0;i<pixels;++i) std::copy_n(rgba+i*4,3,rgb.data()+i*3);
    OCIO::PackedImageDesc desc(rgb.data(),pixels,1,3);processor->cpu->apply(desc);
    for(int i=0;i<pixels;++i) std::copy_n(rgb.data()+i*3,3,rgba+i*4);
    return 0;
}
}

static void installFilePipeline(ColourPipeline *pipeline) {
    oma_colour_set_profile_processor([](const unsigned char *icc,int size,int output,char *error,int errorSize,void *) -> void * {
        try {return new FileProcessor(iccProcessor(QByteArray(reinterpret_cast<const char *>(icc),size),output));}
        catch(const std::exception &e) {qstrncpy(error,e.what(),errorSize);return nullptr;}
    });
    oma_colour_set_pipeline([](const unsigned char *icc,int size,int working,const char *path,char *error,int errorSize,void *user) {
        return static_cast<ColourPipeline *>(user)->inputProcessor(icc,size,working,path,error,errorSize);
    },applyFileProcessor,[](void *p) { delete static_cast<FileProcessor *>(p); },
    [](const char *path,void *user) {
        auto *pipeline=static_cast<ColourPipeline *>(user);const QString file=QString::fromUtf8(path);
        if(!oma_doc_saving_working())return pipeline->exportFile(file);
        auto options=pipeline->exportDefaults("psd");options["metadata"]=2;
        options["bits"]=oma_doc_psd_depth() ? oma_doc_psd_depth():32;
        int size=0;const auto *bytes=oma_doc_source_profile(&size);
        const QColorSpace source=QColorSpace::fromIccProfile(QByteArray(reinterpret_cast<const char *>(bytes),size));
        options["outputSpace"]=source.isValid() && source.colorModel()==QColorSpace::ColorModel::Rgb ? "Source profile" : "Oma / sRGB";
        return pipeline->exportFile(file,options);
    },
    [](const char *path,int imageId,char *error,int size,void *user) {return static_cast<ColourPipeline *>(user)->importFileInfo(path,imageId,error,size);},pipeline);
    oma_colour_set_native_preview_policy([](void *user) {
        return static_cast<ColourPipeline *>(user)->inputSpace()==QStringLiteral(OMA_COLOUR_INPUT_AUTOMATIC) ? 1:0;
    });
    oma_colour_set_input_name([](void *user) -> const char * {
        // Copied by the engine at once; valid until the next call.
        static QByteArray name;name=static_cast<ColourPipeline *>(user)->inputSpace().toUtf8();
        return name.constData();
    });
}

QStringList ColourPipeline::fileSpaces() const {
    return m_state ? fileSpaceNames(m_state->config) : QStringList();
}

bool ColourPipeline::setFileSpaces(const QString &input,const QString &output,bool persist) {
    try {
        if (input!="Automatic (ICC)") spaceProcessor(m_state->config,input,false);
        if (output!="Source profile") spaceProcessor(m_state->config,output,true);
        m_inputSpace=input;m_outputSpace=output;
        if (persist) { QSettings s;s.setValue("colour/input",input);s.setValue("colour/output",output); }
        m_error.clear();emit fileSpacesChanged();emit errorChanged();return true;
    } catch (const std::exception &e) { m_error=QString::fromUtf8(e.what());emit errorChanged();return false; }
}

void *ColourPipeline::inputProcessor(const unsigned char *icc,int size,bool working,const char *path,char *error,int errorSize) {
    try {
        if (!m_state) throw std::runtime_error("The OCIO configuration is unavailable.");
        // Saved working masters use their profile, independently of an input
        // override intended for new footage. They must never decode twice.
        QString input=m_previewImport ? QStringLiteral("Automatic (ICC)") : m_inputSpace;
        QByteArray profile(reinterpret_cast<const char *>(icc),size);
        if (!working && input=="Automatic (ICC)" && QFileInfo(QString::fromUtf8(path)).suffix().compare("exr",Qt::CaseInsensitive)==0) {
            Imf::InputFile file(path);
            const QString tagged=exrString(file.header(),"oma:colorSpace");
            if (!tagged.isEmpty()) {
                if (tagged.startsWith("Config / ") && exrString(file.header(),"oma:configId")!=configId())
                    throw std::runtime_error("This OpenEXR uses a different OCIO configuration. Load that configuration or choose its input colour space explicitly.");
                if (tagged=="Source profile") profile=QByteArray::fromBase64(exrString(file.header(),"oma:icc").toLatin1());
                else input=tagged;
            }
        }
        if (working || input=="Automatic (ICC)") return new FileProcessor(iccProcessor(profile,false));
        return new FileProcessor{spaceProcessor(m_state->config,input,false)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS),false};
    } catch (const std::exception &e) { qstrncpy(error,e.what(),errorSize);return nullptr; }
}

namespace {
int exportFormat(QString suffix) {
    suffix=suffix.toLower();if(suffix=="jpeg")suffix="jpg";if(suffix=="tiff")suffix="tif";
    if(suffix=="psb")suffix="psd";   // the reference editor’s large document format, same layered path
    return QStringList{"png","jpg","webp","tif","exr","psd"}.indexOf(suffix);
}
}
bool ColourPipeline::layeredDuotone() const { return oma_doc_psd_layered_duotone(); }
QVariantMap ColourPipeline::exportDefaults(const QString &format) const {
    const int id=exportFormat(format);
    const bool inks=id==5 && layeredDuotone();
    return {{"format",id},{"quality",90},{"bits",id==3 || id==4 ? 32 : id==5 && !inks ? 16 : 8},{"compression",id==0 ? 6 : 1},
        {"progressive",true},{"lossless",false},{"metadata",0},{"background",id==1 ? 1 : 0},{"outputSpace",inks ? QStringLiteral("Source profile") : m_outputSpace}};
}
QString ColourPipeline::exportOptionsError(const QString &path,const QVariantMap &options) const {
    const int id=exportFormat(QFileInfo(path).suffix());
    if(id<0)return tr("Choose PNG, JPEG, WebP, TIFF, OpenEXR, PSD or PSB for export.");
    if(options.value("format",-1).toInt()!=id)return tr("The filename extension does not match the chosen export format.");
    auto integer=[&](const char *key,int lo,double hi) {
        bool ok=false;const double value=options.value(key).toDouble(&ok);
        return ok && std::isfinite(value) && value==std::floor(value) && value>=lo && value<=hi;
    };
    if(!integer("quality",0,100) || !integer("metadata",0,2) || !integer("background",0,2) ||
       !integer("compression",0,id==0 ? 9 : 2) || !integer("bits",8,32))return tr("An export setting is outside its allowed range.");
    if((options.contains("boardId") && !integer("boardId",0,INT_MAX)) ||
       (options.contains("compId") && !integer("compId",0,4294967295.)))
        return tr("Choose a valid artboard and layer comp.");
    if(id==5 && (options.value("boardId").toInt() || options.value("compId").toUInt()))
        return tr("Choose a flat image format for an individual artboard or layer comp.");
    const int bits=options.value("bits").toInt();
    if((id==0 && bits!=8 && bits!=16) || ((id==1 || id==2) && bits!=8) ||
       (id==3 && bits!=8 && bits!=16 && bits!=32) || (id==4 && bits!=32) ||
       (id==5 && bits!=8 && bits!=16 && bits!=32))return tr("This precision is not supported by the chosen format.");
    if(options.value("progressive").metaType().id()!=QMetaType::Bool || options.value("lossless").metaType().id()!=QMetaType::Bool)
        return tr("Export settings are incomplete or invalid.");
    const QString space=options.value("outputSpace").toString();
    if(id==5 && (space!="Source profile" || bits!=8) && layeredDuotone())
        return tr("To keep the duotone layers, choose Source profile and 8-bit integer. To change the colour space, merge a copy first.");
    if(space!="Source profile" && !fileSpaces().contains(space))return tr("Choose an available output colour space.");
    if(id!=4 && space.startsWith("Config / "))return tr("Arbitrary configuration outputs require OpenEXR. Choose an Oma RGB output space for this format.");
    return {};
}

int ColourPipeline::exportFile(const QString &path) {
    return exportFile(path,exportDefaults(QFileInfo(path).suffix()));
}
int ColourPipeline::exportFile(const QString &path,const QVariantMap &options) {
    m_error.clear();emit errorChanged();
    try {
        const QString invalid=exportOptionsError(path,options);
        if(!invalid.isEmpty())throw std::runtime_error(invalid.toStdString());
        if (!oma_doc_is_float_linear()) throw std::runtime_error("The document is not a linear working image.");
        const int board=options.value("boardId").toInt();
        const uint comp=options.value("compId").toUInt();
        OmaArtboardInfo info{};
        if(board && oma_artboard_get(board,&info))throw std::runtime_error("The selected artboard no longer exists.");
        const int w=board ? info.width : oma_doc_width(),h=board ? info.height : oma_doc_height();
        if(!validSize(w,h))throw std::runtime_error("This image exceeds the full-image export size limit.");
        const int format=exportFormat(QFileInfo(path).suffix());const bool exr=format==4,psd=format==5;
        const QString outputSpace=options.value("outputSpace").toString();
        const int metadata=options.value("metadata").toInt();
        const int background=format==1 ? std::max(1,options.value("background").toInt()) : options.value("background").toInt();
        OmaExportOptions native={format,options.value("quality").toInt(),options.value("bits").toInt(),options.value("compression").toInt(),
            options.value("progressive").toBool(),options.value("lossless").toBool(),metadata,background==0,
            outputSpace==QStringLiteral("Source profile")};
        std::vector<float> pixels;
        if(!psd) {   // a layered export converts layer by layer in the engine
            pixels.resize(size_t(w)*h*4);
            if(board || comp) {
                char *message=nullptr;
                const int failed=oma_design_read_linear(board,comp,w,h,pixels.data(),&message);
                std::unique_ptr<char,decltype(&std::free)> reason(message,&std::free);
                if(failed)throw std::runtime_error(message ? message : "Could not render this design.");
            } else if (oma_doc_read_linear(0,0,w,h,pixels.data())) throw std::runtime_error("Could not read the working image.");
        }
        // Flatten in linear working light, before the file output transform.
        if(background && !psd)for(size_t i=0;i<pixels.size();i+=4) {
            const float alpha=std::clamp(pixels[i+3],0.f,1.f),matte=background==1 ? 1.f : 0.f;
            for(int c=0;c<3;++c)pixels[i+c]=pixels[i+c]*alpha+matte*(1-alpha);
            pixels[i+3]=1;
        }
        QByteArray profile;
        FileProcessor processor;
        bool linear=false;
        if (outputSpace=="Source profile") {
            int size=0;const auto *bytes=oma_doc_source_profile(&size);
            profile=QByteArray(reinterpret_cast<const char *>(bytes),size);
            // The layered PSD writer keeps neutral samples and the original
            // gray ICC itself. The RGB processor is only for layers that
            // need conversion, as on a working Save. A gray ICC cannot
            // serve as that processor's RGB destination.
            const bool nativeGray=psd && oma_doc_psd_depth() && profile.mid(16,4)=="GRAY";
            if (profile.isEmpty() || nativeGray) profile=QColorSpace(QColorSpace::SRgb).iccProfile();
            processor=iccProcessor(profile,true);
            linear=QColorSpace::fromIccProfile(profile).transferFunction()==QColorSpace::TransferFunction::Linear;
        } else {
            processor={spaceProcessor(m_state->config,outputSpace,true)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_LOSSLESS),false};
            if (outputSpace=="Oma / sRGB") profile=QColorSpace(QColorSpace::SRgb).iccProfile();
            else if (outputSpace=="Oma / Display P3") profile=QColorSpace(QColorSpace::DisplayP3).iccProfile();
            else if (outputSpace=="Oma / Linear Rec.709") { profile=QColorSpace(QColorSpace::SRgbLinear).iccProfile();linear=true; }
            else if (!exr) throw std::runtime_error("Choose an Oma RGB output space for this file format; arbitrary configuration outputs require OpenEXR.");
        }
        // PSD blends integer layers in the profile encoding. Preserve
        // a wholly linear layer stack with the selected RGB primaries and a
        // linear transfer curve, carried in the file's embedded ICC profile.
        if(psd && !linear && oma_doc_psd_linear_blending()) {
            QColorSpace space=QColorSpace::fromIccProfile(profile);
            if(!space.isValid())throw std::runtime_error("Cannot describe the PSD output colour space.");
            const QString originalDescription=space.description();
            space.setTransferFunction(QColorSpace::TransferFunction::Linear);
            // Qt gives custom linear spaces an empty ICC description.
            // PSD discards that otherwise valid profile on open and
            // falls back to its working RGB, changing every layer's colours.
            if(space.description().isEmpty())space.setDescription(QStringLiteral("OmaImage Linear ")+
                (originalDescription.isEmpty() ? QStringLiteral("RGB") : originalDescription));
            profile=space.iccProfile();processor=iccProcessor(profile,true);linear=true;
        }
        // No active Display/View processor or viewing exposure is used here.
        if(psd) {
            const int result=oma_doc_export_layered(path.toUtf8().constData(),reinterpret_cast<const unsigned char *>(profile.constData()),profile.size(),linear,native.bits,
                                      [](float *rgba,int pixels,void *user) {return applyFileProcessor(user,rgba,pixels);},&processor,&native);
            if(result==OMA_LAYERED_EXPORT_CLIPPING)
                throw std::runtime_error("Clipping the layers to this integer PSD changes their combined appearance. Use a suitable PSD precision or merge a copy of the affected layers before saving.");
            if(result==OMA_LAYERED_EXPORT_TEXT_COMPOSITION)
                throw std::runtime_error("This text cannot be kept editable in the layered file, and exporting it as pixels would change its colours. Merge a copy of the text with its background before saving to PSD.");
            if(result)
                throw std::runtime_error("The layered export could not be written.");
            return 0;
        }
        if (applyFileProcessor(&processor,pixels.data(),w*h)) throw std::runtime_error("The output contains invalid colour values.");
        if (exr) {
            QSaveFile destination(path);
            if (!destination.open(QIODevice::WriteOnly)) throw std::runtime_error("Could not open the OpenEXR output file.");
            ExrOutputStream stream(destination);
            {
                Imf::Header header(w,h);
                const Imf::Compression compressions[]={Imf::NO_COMPRESSION,Imf::ZIP_COMPRESSION,Imf::PIZ_COMPRESSION};
                header.compression()=compressions[native.compression];
                for (const char *channel:{"R","G","B","A"}) header.channels().insert(channel,Imf::Channel(Imf::FLOAT));
                header.insert("oma:colorSpace",Imf::StringAttribute(outputSpace.toStdString()));
                header.insert("oma:configId",Imf::StringAttribute(configId().toStdString()));
                if(metadata==2) {
                    header.insert("oma:config",Imf::StringAttribute(configPath().toStdString()));
                    std::unique_ptr<char,decltype(&std::free)> xml(oma_doc_metadata_xml(),&std::free);
                    if(xml && *xml)header.insert("oma:metadata",Imf::StringAttribute(xml.get()));
                }
                if(metadata>0) {
                    const char *names[]={"title","owner","comments","keywords","copyright"};
                    for(int i=0;i<5;++i) {
                        std::unique_ptr<char,decltype(&std::free)> field(oma_doc_metadata_field(i),&std::free);
                        if(field && *field)header.insert(names[i],Imf::StringAttribute(field.get()));
                    }
                }
                double xres=72,yres=72;oma_image_get_resolution(&xres,&yres);
                header.insert("xDensity",Imf::FloatAttribute(xres));header.pixelAspectRatio()=yres/xres;
                header.insert("oma:viewBaked",Imf::StringAttribute("false"));
                if (!profile.isEmpty()) header.insert("oma:icc",Imf::StringAttribute(profile.toBase64().toStdString()));
                if (outputSpace=="Oma / Linear Rec.709")
                    header.insert("chromaticities",Imf::ChromaticitiesAttribute(Imf::Chromaticities()));
                Imf::FrameBuffer frame;
                int component=0;
                for (const char *channel:{"R","G","B","A"})
                    frame.insert(channel,Imf::Slice(Imf::FLOAT,reinterpret_cast<char *>(pixels.data()+component++),4*sizeof(float),size_t(w)*4*sizeof(float)));
                Imf::OutputFile file(stream,header);file.setFrameBuffer(frame);file.writePixels(h);
            }
            if (!destination.commit()) throw std::runtime_error("Could not finish the OpenEXR output file.");
            return 0;
        }
        if(oma_pixels_write_output(path.toUtf8().constData(),pixels.data(),w,h,reinterpret_cast<const unsigned char *>(profile.constData()),profile.size(),linear,&native))
            throw std::runtime_error("The image codec could not write this export.");
        return 0;
    } catch (const std::exception &e) {
        m_error=QString::fromUtf8(e.what());emit errorChanged();return 1;
    }
}

QImage ColourPipeline::exportPreviewFile(const QString &path) {
    QScopedValueRollback<bool> importing(m_previewImport,true);
    std::vector<float> pixels(640*480*4);int w=0,h=0;
    if(oma_file_preview_linear(path.toUtf8().constData(),640,480,pixels.data(),&w,&h)) {
        m_error=tr("The exported file could not be decoded for preview.");emit errorChanged();return {};
    }
    return render(pixels.data(),w,h);
}

int ColourPipeline::importFileInfo(const char *path,int imageId,char *error,int errorSize) {
    if(QFileInfo(QString::fromUtf8(path)).suffix().compare("exr",Qt::CaseInsensitive))return 0;
    try {
        Imf::InputFile file(path);const auto &header=file.header();
        const auto *density=header.findTypedAttribute<Imf::FloatAttribute>("xDensity");
        const double xres=density ? density->value() : 0,yres=xres*header.pixelAspectRatio();
        const auto xml=exrString(header,"oma:metadata").toUtf8();
        if(xml.size()>8*1024*1024 || xml.contains('\0'))throw std::runtime_error("The OpenEXR metadata is too large or invalid.");
        const char *names[]={"title","owner","comments","keywords","copyright"};
        QByteArray encoded[5];const char *fields[5];
        for(int i=0;i<5;++i) {
            encoded[i]=exrString(header,names[i]).toUtf8();fields[i]=encoded[i].constData();
            if(encoded[i].contains('\0'))throw std::runtime_error("An OpenEXR description field contains an invalid character.");
        }
        if(oma_image_import_file_info(imageId,xres,yres,xml.constData(),fields))throw std::runtime_error("The OpenEXR file information could not be restored.");
        return 0;
    } catch(const std::exception &e) {qstrncpy(error,e.what(),errorSize);return 1;}
}

bool ColourPipeline::importClipboardImage(const QImage &image) {
    try {
        if (image.isNull() || !validSize(image.width(),image.height())) return false;
        const QByteArray profile=(image.colorSpace().isValid() ? image.colorSpace() : QColorSpace(QColorSpace::SRgb)).iccProfile();
        auto processor=iccProcessor(profile,false);
        // Component conversion only; preserve the source's encoded float
        // values and let OCIO perform the input colour conversion.
        QImage pixels=image.convertToFormat(QImage::Format_RGBA32FPx4);
        for(int y=0;y<pixels.height();++y)
            if (applyFileProcessor(&processor,reinterpret_cast<float *>(pixels.scanLine(y)),pixels.width()))
                throw std::runtime_error("The clipboard profile cannot describe its HDR values.");
        return oma_clip_import_linear(reinterpret_cast<const float *>(pixels.constBits()),pixels.width(),pixels.height())==0;
    } catch (const std::exception &e) { m_error=QString::fromUtf8(e.what());emit errorChanged();return false; }
}

QImage ColourPipeline::clipboardImage() const {
    int w=0,h=0;
    std::unique_ptr<float,decltype(&std::free)> pixels(oma_clip_export_linear(&w,&h),&std::free);
    if (!pixels || !validSize(w,h)) return {};
    encodeSrgb(pixels.get(),w,h);
    QImage image(w,h,QImage::Format_RGBA8888);
    for(int y=0;y<h;++y) for(int x=0;x<w*4;++x) image.scanLine(y)[x]=byte(pixels.get()[size_t(y)*w*4+x]);
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}
