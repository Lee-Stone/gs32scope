#pragma once

#include "GuiHelper.hpp"
#include "Plot.hpp"
#include "Statistics.hpp"

class StatisticsWindow
{
   public:
	void drawAnalog(std::shared_ptr<Plot> plt)
	{
		std::vector<std::string> serNames{"关闭"};
		if (plt->getType() == Plot::Type::CURVE && plt->getXAxisSeries()->getSize() > 0)
			for (const auto& [name, ser] : plt->getSeriesMap())
				if (ser->visible && ser->buffer->getSize() > 0)
					serNames.push_back(name);

		if (plt->statisticsSeries < 0 || plt->statisticsSeries >= static_cast<int>(serNames.size()))
			plt->statisticsSeries = 0;
		bool enabled = plt->statisticsSeries != 0;
		ImGui::BeginDisabled(serNames.size() == 1);
		if (ImGui::Checkbox("##enableStats", &enabled))
			plt->statisticsSeries = enabled && serNames.size() > 1 ? 1 : 0;
		ImGui::EndDisabled();
		if (plt->statisticsSeries != 0)
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::Combo("##stats", &plt->statisticsSeries, serNames);
		}

		if (plt->statisticsSeries != 0)
		{
			static bool selectRange = false;
			ImGui::Begin("统计");

			auto ser = plt->getSeries(serNames[plt->statisticsSeries]);

			ImGui::ColorEdit4("##", &ser->var->getColor().r, ImGuiColorEditFlags_NoInputs);
			ImGui::SameLine();
			ImGui::Text("%s", ser->var->getName().c_str());

			ImGui::Text("选择范围: ");
			ImGui::SameLine();
			ImGui::Checkbox("##selectrange", &selectRange);

			plt->stats.setState(selectRange);
			auto* timeBuf = plt->getXAxisSeries();
			double start = plt->stats.getValueX0();
			double end = plt->stats.getValueX1();
			if (!selectRange)
			{
				start = timeBuf->getOldestValue();
				end = timeBuf->getNewestValue();
			}

			Statistics::AnalogResults results;
			Statistics::calculateResults(ser.get(), timeBuf, start, end, results);

			GuiHelper::drawDescriptionWithNumber("t0:       ", start);
			GuiHelper::drawDescriptionWithNumber("t1:       ", end);
			GuiHelper::drawDescriptionWithNumber("t1-t0:    ", end - start);
			GuiHelper::drawDescriptionWithNumber("最小值:   ", results.min);
			GuiHelper::drawDescriptionWithNumber("最大值:   ", results.max);
			GuiHelper::drawDescriptionWithNumber("差值:     ", results.max - results.min);
			GuiHelper::drawDescriptionWithNumber("平均值:   ", results.mean);
			GuiHelper::drawDescriptionWithNumber("标准差:   ", results.stddev);
			ImGui::End();
		}
		else
			plt->stats.setState(false);
	}

	void drawDigital(std::shared_ptr<Plot> plt)
	{
		std::vector<std::string> serNames{"关闭"};
		for (auto& [name, ser] : plt->getSeriesMap())
			serNames.push_back(name);

		if (plt->statisticsSeries < 0 || plt->statisticsSeries >= static_cast<int>(serNames.size()))
			plt->statisticsSeries = 0;
		bool enabled = plt->statisticsSeries != 0;
		if (ImGui::Checkbox("##enableStats", &enabled))
			plt->statisticsSeries = enabled && serNames.size() > 1 ? 1 : 0;
		if (plt->statisticsSeries != 0)
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::Combo("##stats", &plt->statisticsSeries, serNames);
		}

		if (plt->statisticsSeries != 0)
		{
			static bool selectRange = false;
			ImGui::Begin("统计");

			auto ser = plt->getSeries(serNames[plt->statisticsSeries]);

			ImGui::ColorEdit4("##", &ser->var->getColor().r, ImGuiColorEditFlags_NoInputs);
			ImGui::SameLine();
			ImGui::Text("%s", ser->var->getName().c_str());

			ImGui::Text("选择范围: ");
			ImGui::SameLine();
			ImGui::Checkbox("##selectrange", &selectRange);

			plt->stats.setState(selectRange);
			auto* timeBuf = plt->getXAxisSeries();
			double start = plt->stats.getValueX0();
			double end = plt->stats.getValueX1();
			if (!selectRange)
			{
				start = timeBuf->getOldestValue();
				end = timeBuf->getNewestValue();
			}

			Statistics::DigitalResults results;
			Statistics::calculateResults(ser.get(), timeBuf, start, end, results);

			GuiHelper::drawDescriptionWithNumber("t0:       ", start);
			GuiHelper::drawDescriptionWithNumber("t1:       ", end);
			GuiHelper::drawDescriptionWithNumber("t1-t0:    ", end - start);
			GuiHelper::drawDescriptionWithNumber("低电平:   ", results.Lmin);
			GuiHelper::drawDescriptionWithNumber("高电平:   ", results.Lmax);
			GuiHelper::drawDescriptionWithNumber("下限:     ", results.Hmin);
			GuiHelper::drawDescriptionWithNumber("上限:     ", results.Hmax);
			GuiHelper::drawDescriptionWithNumber("最小频率: ", results.fmin);
			GuiHelper::drawDescriptionWithNumber("最大频率: ", results.fmax);
			ImGui::End();
		}
		else
			plt->stats.setState(false);
	}
};
